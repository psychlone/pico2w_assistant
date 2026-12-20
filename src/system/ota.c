#include <stdio.h>
#include <string.h>
#include <stdlib.h>             // strtoul()
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"    // cyw43_arch_lwip_begin/end
#include "pico/bootrom.h"       // rom_*(): ask the boot ROM about slots, restart, "buy"
#include "pico/flash.h"         // flash_safe_execute()
#include "hardware/flash.h"     // flash_range_erase(), flash_range_program()
#include "hardware/watchdog.h"
#include "boot/picobin.h"       // PICOBIN_PARTITION_LOCATION_*: decode where a slot is
#include "boot/uf2.h"           // RP2350_ARM_S_FAMILY_ID: "Arm program for the RP2350"
#include "boot/picoboot_constants.h"    // REBOOT2_FLAG_*: kinds of restart
#include "lwip/tcp.h"

#include "ota.h"
#include "crc32.h"
#include "wifi.h"
#include "supervisor.h"

#if __has_include("wifi_credentials.h")
#include "wifi_credentials.h"
#endif

#define OTA_PORT        4243
#define TRIAL_MS        60000   // a new firmware must reach the home network within this time
#define HEADER_MAX      128

typedef enum {
    WAITING,        // no PC connected
    HEADER,         // reading the line "OTA <size> <crc> <key>"
    RECEIVING,      // firmware bytes -> flash
    RESTARTING,     // all checked: restart into the new firmware soon
} stage_t;

static struct tcp_pcb *listener;
static struct tcp_pcb *conn;            // the connected PC (one at a time)
static struct pbuf *held;               // received bytes not used yet (still in lwIP's buffers)
static bool pc_closed;                  // the PC hung up, or the connection broke
static stage_t stage = WAITING;

static char header[HEADER_MAX];
static size_t header_len;

static uint32_t image_size, image_crc;
static uint32_t slot_offset, slot_size; // the slot being written: bytes from the start of flash
static uint32_t written;                // bytes already in flash
static uint8_t sector[FLASH_SECTOR_SIZE];
static uint32_t fill;                   // bytes waiting in sector[]
static absolute_time_t started, restart_at;

static bool on_trial;                   // running a new firmware that isn't kept yet
static absolute_time_t trial_end;

static uint8_t __aligned(4) workarea[4096];     // scratch memory some boot ROM calls need

// ---------- lwIP callbacks: only store what happened, ota_poll() does the work ----------

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    if (p == NULL) {                    // the PC closed the connection
        pc_closed = true;
        return ERR_OK;
    }
    if (held == NULL) {
        held = p;
    } else {
        pbuf_cat(held, p);              // add to the end of the chain
    }
    // No tcp_recved() here: the PC may only send more once ota_poll() has used these bytes.
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    conn = NULL;                        // lwIP has already freed the connection
    pc_closed = true;
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    if (err != ERR_OK || pcb == NULL) {
        return ERR_VAL;
    }
    if (conn != NULL || stage != WAITING) {     // one update at a time
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    conn = pcb;
    pc_closed = false;
    header_len = 0;
    stage = HEADER;
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    return ERR_OK;
}

// ---------- helpers (called with the lwIP lock held) ----------

// Copy up to max received bytes into dst. Returns how many.
static size_t take(void *dst, size_t max)
{
    if (held == NULL || conn == NULL) {
        return 0;
    }
    size_t n = held->tot_len < max ? held->tot_len : max;
    pbuf_copy_partial(held, dst, n, 0);
    held = pbuf_free_header(held, n);   // drop the bytes we used
    tcp_recved(conn, n);                // and let the PC send that many more
    return n;
}

static void reply(const char *text)
{
    if (conn != NULL) {
        tcp_write(conn, text, strlen(text), TCP_WRITE_FLAG_COPY);
        tcp_output(conn);
    }
}

// Send a last message, close the connection and forget the transfer.
static void finish(const char *text)
{
    printf("[ota] %s", text);
    reply(text);
    if (held != NULL) {
        pbuf_free(held);
        held = NULL;
    }
    if (conn != NULL) {
        tcp_recv(conn, NULL);
        tcp_err(conn, NULL);
        if (tcp_close(conn) != ERR_OK) {
            tcp_abort(conn);
        }
        conn = NULL;
    }
    stage = WAITING;
}

// ---------- slots ----------

// Decode "first sector / last sector" from the boot ROM's partition description.
static void decode_location(uint32_t location, uint32_t *offset, uint32_t *size)
{
    uint32_t first = (location & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
    uint32_t last  = (location & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB;
    *offset = first * FLASH_SECTOR_SIZE;
    *size = (last + 1 - first) * FLASH_SECTOR_SIZE;
}

// The slot (partition) we are running from: 0 = A, 1 = B, negative = no partition table.
static int running_slot(void)
{
    boot_info_t info;
    if (!rom_get_boot_info(&info)) {
        return -1;
    }
    return info.partition;
}

// Where a slot is in flash.
static bool slot_location(int slot, uint32_t *offset, uint32_t *size)
{
    if (slot < 0 || rom_load_partition_table(workarea, sizeof workarea, false) < 0) {
        return false;
    }
    uint32_t info[3];
    int rc = rom_get_partition_table_info(info, 3, PT_INFO_PARTITION_LOCATION_AND_FLAGS
                                                   | PT_INFO_SINGLE_PARTITION | ((uint32_t)slot << 24));
    if (rc != 3) {
        return false;
    }
    decode_location(info[1], offset, size);
    return true;
}

// Ask the boot ROM where new firmware should go: the same choice it makes for a UF2 file
// copied in BOOTSEL mode, which is the slot that is not running.
static bool find_target_slot(void)
{
    resident_partition_t part;
    if (rom_get_uf2_target_partition(workarea, sizeof workarea, RP2350_ARM_S_FAMILY_ID, &part) < 0) {
        return false;
    }
    uint32_t run_offset, run_size;      // also loads the partition table
    if (!slot_location(running_slot(), &run_offset, &run_size)) {
        return false;                   // not running from a slot: no partition table
    }
    if (rom_get_uf2_target_partition(workarea, sizeof workarea, RP2350_ARM_S_FAMILY_ID, &part) < 0) {
        return false;
    }
    decode_location(part.permissions_and_location, &slot_offset, &slot_size);
    return slot_offset != run_offset;   // never overwrite the program that is running
}

// ---------- the update ----------

// "OTA <size> <crc32 hex> <key>": check it and get ready to receive.
static void start_update(void)
{
    char *rest;
    char *word = strtok_r(header, " ", &rest);
    char *size_text = strtok_r(NULL, " ", &rest);
    char *crc_text = strtok_r(NULL, " ", &rest);
    char *key = strtok_r(NULL, " \r", &rest);

#ifndef OTA_KEY
    finish("error: no OTA_KEY in config/wifi_credentials.h, updates are off\n");
    return;
#else
    if (word == NULL || strcmp(word, "OTA") != 0 || size_text == NULL || crc_text == NULL || key == NULL) {
        finish("error: expected 'OTA <size> <crc32> <key>'\n");
        return;
    }
    if (strcmp(key, OTA_KEY) != 0) {
        finish("error: wrong key\n");
        return;
    }
#endif
    image_size = strtoul(size_text, NULL, 10);
    image_crc = strtoul(crc_text, NULL, 16);
    if (!find_target_slot()) {
        finish("error: no free firmware slot (is the partition table loaded?)\n");
        return;
    }
    if (image_size == 0 || image_size > slot_size) {
        finish("error: bad size\n");
        return;
    }
    written = 0;
    fill = 0;
    started = get_absolute_time();
    stage = RECEIVING;
    printf("[ota] receiving %lu bytes into slot at 0x%06lx (%lu KB)\n",
           (unsigned long)image_size, (unsigned long)slot_offset, (unsigned long)(slot_size / 1024));
    reply("ready\n");
}

typedef struct {
    uint32_t offset;
    const uint8_t *data;
} sector_job_t;

// Runs with interrupts off (see flash_safe_execute): nothing may run from flash meanwhile.
static void write_sector(void *param)
{
    const sector_job_t *job = param;
    flash_range_erase(job->offset, FLASH_SECTOR_SIZE);
    flash_range_program(job->offset, job->data, FLASH_SECTOR_SIZE);
}

// Called when every byte is in flash: compare the flash with the PC's CRC.
static void check_update(void)
{
    // Read through the "no translate" window: XIP_BASE would show the running slot.
    const uint8_t *in_flash = (const uint8_t *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + slot_offset);
    uint32_t crc = crc32(in_flash, image_size);
    float seconds = absolute_time_diff_us(started, get_absolute_time()) / 1e6f;
    char text[96];
    if (crc != image_crc) {
        snprintf(text, sizeof text, "error: CRC in flash %08lx, expected %08lx\n",
                 (unsigned long)crc, (unsigned long)image_crc);
        finish(text);
        return;
    }
    snprintf(text, sizeof text, "ok: %lu bytes in %.1f s, CRC good, restarting\n",
             (unsigned long)image_size, seconds);
    finish(text);
    stage = RESTARTING;
    restart_at = make_timeout_time_ms(500);    // time for the reply to reach the PC
}

void ota_poll(void)
{
    bool sector_ready = false;

    cyw43_arch_lwip_begin();
    if (stage == HEADER) {
        char c;
        while (stage == HEADER && take(&c, 1) == 1) {
            if (c == '\n') {
                header[header_len] = '\0';
                start_update();
            } else if (header_len < HEADER_MAX - 1) {
                header[header_len++] = c;
            } else {
                finish("error: header too long\n");
            }
        }
    }
    if (stage == RECEIVING) {
        uint32_t want = image_size - written;   // bytes still to come
        if (want > FLASH_SECTOR_SIZE) {
            want = FLASH_SECTOR_SIZE;
        }
        fill += take(sector + fill, want - fill);
        sector_ready = (fill == want);
    }
    if ((stage == HEADER || stage == RECEIVING) && pc_closed && !sector_ready) {
        finish("error: connection closed before the end\n");
    }
    cyw43_arch_lwip_end();

    // Flash work happens outside the lwIP lock: it stops everything for ~50 ms.
    if (sector_ready) {
        memset(sector + fill, 0xFF, FLASH_SECTOR_SIZE - fill);     // pad the last sector
        sector_job_t job = { slot_offset + written, sector };
        int err = flash_safe_execute(write_sector, &job, 100);
        cyw43_arch_lwip_begin();
        if (err != PICO_OK) {
            finish("error: flash write not possible\n");
        } else {
            written += fill;
            fill = 0;
            if (written == image_size) {
                check_update();
            }
        }
        cyw43_arch_lwip_end();
    }

    if (stage == RESTARTING && time_reached(restart_at)) {
        // "Flash update" restart: the boot ROM prefers the slot that starts at this address.
        rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS,
                   10, XIP_BASE + slot_offset, 0);
        while (true) {
            tight_loop_contents();      // don't feed the watchdog: the restart uses it
        }
    }

    // A new firmware is kept ("bought") only once it has proven it can reach the network.
    if (on_trial && wifi_is_up()) {
        on_trial = false;
        int rc = rom_explicit_buy(workarea, sizeof workarea);
        supervisor_watchdog_on();       // buying also stops the watchdog (it was the trial timer)
        if (rc == 0) {
            printf("[ota] new firmware works: kept\n");
        } else {
            printf("[ota] keeping the new firmware failed (error %d)\n", rc);
        }
    } else if (on_trial && time_reached(trial_end)) {
        printf("[ota] new firmware did not reach the network in %d s: back to the old one\n", TRIAL_MS / 1000);
        stdio_flush();
        watchdog_reboot(0, 0, 10);      // a normal restart skips a firmware that wasn't kept
        while (true) {
            tight_loop_contents();
        }
    }
}

void ota_start(void)
{
    if (rom_get_last_boot_type() == BOOT_TYPE_FLASH_UPDATE) {
        on_trial = true;
        trial_end = make_timeout_time_ms(TRIAL_MS);
        printf("[ota] new firmware on trial: kept once the home network is up (%d s)\n", TRIAL_MS / 1000);
    }

    cyw43_arch_lwip_begin();
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (pcb != NULL && tcp_bind(pcb, IP_ANY_TYPE, OTA_PORT) == ERR_OK) {
        listener = tcp_listen_with_backlog(pcb, 1);
        tcp_accept(listener, on_accept);
        printf("[ota] waiting for firmware on port %d\n", OTA_PORT);
    } else {
        printf("[ota] could not listen on port %d\n", OTA_PORT);
    }
    cyw43_arch_lwip_end();
}

void ota_print(void)
{
    int slot = running_slot();
    uint32_t offset, size;
    if (slot >= 0 && slot_location(slot, &offset, &size)) {
        printf("running from slot %c at flash 0x%06lx (%lu KB)\n", 'A' + slot,
               (unsigned long)offset, (unsigned long)(size / 1024));
    } else {
        printf("running without A/B slots (no partition table): updates not possible\n");
    }
    if (on_trial) {
        printf("new firmware on trial, %lld s left to reach the network\n",
               absolute_time_diff_us(get_absolute_time(), trial_end) / 1000000);
    }
    switch (stage) {
    case WAITING:    printf("updater: waiting on port %d\n", OTA_PORT); break;
    case HEADER:     printf("updater: PC connected\n"); break;
    case RECEIVING:  printf("updater: %lu of %lu bytes written\n", (unsigned long)written, (unsigned long)image_size); break;
    case RESTARTING: printf("updater: restarting\n"); break;
    }
}
