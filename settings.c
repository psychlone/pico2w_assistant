#include <stdio.h>
#include <string.h>
#include <stddef.h>             // offsetof()
#include "pico/stdlib.h"
#include "pico/flash.h"         // flash_safe_execute()
#include "hardware/flash.h"     // flash_range_erase(), flash_range_program()

#include "settings.h"

// Compiled-in defaults, used until something is saved. The file is optional.
#if __has_include("wifi_credentials.h")
#include "wifi_credentials.h"
#endif
#ifndef WIFI_SSID
#define WIFI_SSID       ""
#define WIFI_PASSWORD   ""
#endif

// The last 4 KB sector of the flash chip holds the settings, far away from the program
// (which starts at the beginning of flash).
#define SETTINGS_OFFSET     (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)
#define SETTINGS_MAGIC      0x50494353u     // "PICS": this sector holds our settings
#define SETTINGS_VERSION    1               // bump when settings_t changes shape

// What is stored in flash: the settings wrapped in a check frame.
typedef struct {
    uint32_t   magic;
    uint32_t   version;
    settings_t data;
    uint32_t   crc;         // CRC-32 of everything above
} record_t;

_Static_assert(sizeof(record_t) <= FLASH_PAGE_SIZE, "settings must fit in one flash page");

static settings_t current;
static const char *source = "defaults";     // for settings_print()

// CRC-32 (the one used by zip, Ethernet, PNG), one bit at a time.
static uint32_t crc32(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
    }
    return ~crc;
}

// The flash is mapped into the address space (XIP), so reading it is just a pointer.
static const record_t *stored(void)
{
    return (const record_t *)(XIP_BASE + SETTINGS_OFFSET);
}

static bool record_ok(const record_t *r)
{
    return r->magic == SETTINGS_MAGIC
        && r->version == SETTINGS_VERSION
        && r->crc == crc32(r, offsetof(record_t, crc));
}

void settings_init(void)
{
    const record_t *r = stored();
    if (record_ok(r)) {
        current = r->data;                  // struct assignment copies every byte
        source = "flash";
    } else {
        memset(&current, 0, sizeof current);
        strncpy(current.wifi_ssid, WIFI_SSID, SETTINGS_SSID_MAX);
        strncpy(current.wifi_password, WIFI_PASSWORD, SETTINGS_PASSWORD_MAX);
        source = (r->magic == 0xFFFFFFFFu) ? "defaults (flash empty)" : "defaults (flash damaged)";
    }
    printf("[settings] from %s\n", source);
}

const settings_t *settings_get(void)
{
    return &current;
}

// Runs with interrupts off (see flash_safe_execute): nothing may run from flash meanwhile.
static void write_page(void *param)
{
    flash_range_erase(SETTINGS_OFFSET, FLASH_SECTOR_SIZE);              // all bytes -> 0xFF
    flash_range_program(SETTINGS_OFFSET, param, FLASH_PAGE_SIZE);      // 1 bits -> 0 where needed
}

bool settings_save(const settings_t *new_settings)
{
    if (record_ok(stored()) && memcmp(&stored()->data, new_settings, sizeof *new_settings) == 0) {
        current = *new_settings;
        return true;                        // unchanged: don't wear the flash
    }

    record_t rec;
    memset(&rec, 0, sizeof rec);            // also zeroes padding bytes, so the CRC is repeatable
    rec.magic = SETTINGS_MAGIC;
    rec.version = SETTINGS_VERSION;
    rec.data = *new_settings;
    rec.crc = crc32(&rec, offsetof(record_t, crc));

    static uint8_t page[FLASH_PAGE_SIZE];   // flash is programmed in whole 256-byte pages
    memset(page, 0xFF, sizeof page);
    memcpy(page, &rec, sizeof rec);

    uint64_t t0 = time_us_64();
    int err = flash_safe_execute(write_page, page, 100);
    uint64_t took_us = time_us_64() - t0;
    if (err != PICO_OK) {
        printf("[settings] flash write not possible (error %d)\n", err);
        return false;
    }
    if (!record_ok(stored()) || memcmp(&stored()->data, new_settings, sizeof *new_settings) != 0) {
        printf("[settings] flash write failed: read-back differs\n");
        return false;
    }
    current = *new_settings;
    source = "flash";
    printf("[settings] saved to flash in %.1f ms\n", took_us / 1000.0);
    return true;
}

static void erase_sector(void *param)
{
    flash_range_erase(SETTINGS_OFFSET, FLASH_SECTOR_SIZE);
}

bool settings_reset(void)
{
    int err = flash_safe_execute(erase_sector, NULL, 100);
    if (err != PICO_OK) {
        printf("[settings] flash erase not possible (error %d)\n", err);
        return false;
    }
    settings_init();                        // flash is empty now: load the defaults
    return true;
}

void settings_print(void)
{
    printf("settings from %s\n", source);
    if (current.wifi_ssid[0] != '\0') {
        printf("home network '%s' (%s)\n", current.wifi_ssid,   // never print the password
               current.wifi_password[0] != '\0' ? "password saved" : "open network, no password");
    } else {
        printf("no home network saved\n");
    }
    printf("stored at flash offset 0x%06x (last %u-byte sector of %u KB)\n",
           (unsigned)SETTINGS_OFFSET, (unsigned)FLASH_SECTOR_SIZE, (unsigned)(PICO_FLASH_SIZE_BYTES / 1024));
}
