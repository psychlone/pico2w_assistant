#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "pico/bootrom.h"       // rom_get_last_boot_type()

#include "supervisor.h"
#include "bootsel.h"
#include "settings.h"
#include "led.h"

#define WATCHDOG_MS         5000        // restart if the main loop stalls this long
#define BUTTON_CHECK_MS     50          // how often to look at BOOTSEL
#define FACTORY_HOLD_MS     5000        // hold BOOTSEL this long to erase the settings

// The watchdog's scratch registers keep their value through a reset, but not through power-off.
// The SDK uses scratch[4..7] and the RP2350 boot ROM uses scratch[2..3] (restart parameters),
// so we only use 0..1: both counters share scratch[1], 16 bits each.
#define SCRATCH_MAGIC       0x5AFE0002u     // "scratch[1] holds our counters"
#define S_MAGIC             0
#define S_COUNTS            1               // low 16 bits: restarts, high 16 bits: watchdog restarts

#define BOOTS()             (watchdog_hw->scratch[S_COUNTS] & 0xFFFFu)
#define WATCHDOGS()         (watchdog_hw->scratch[S_COUNTS] >> 16)

static const char *reason = "power-on";
static uint64_t last_poll_us = 0;           // 0 = no main-loop pass yet
static uint64_t max_gap_us = 0;
static uint64_t held_since_us = 0;          // 0 = BOOTSEL not held
static absolute_time_t next_button_check;

void supervisor_watchdog_on(void)
{
    watchdog_enable(WATCHDOG_MS, true);     // true: pause while a debugger has the CPU stopped
}

void supervisor_init(void)
{
    if (watchdog_hw->scratch[S_MAGIC] != SCRATCH_MAGIC) {      // power-on: counters are garbage
        watchdog_hw->scratch[S_MAGIC] = SCRATCH_MAGIC;
        watchdog_hw->scratch[S_COUNTS] = 0;
    }
    if (rom_get_last_boot_type() == BOOT_TYPE_FLASH_UPDATE) {
        reason = "update";                  // restarted into new firmware (over WiFi or picotool)
    } else if (watchdog_enable_caused_reboot()) {
        reason = "watchdog";                // the countdown ran out: the program had stopped
        watchdog_hw->scratch[S_COUNTS] += 1u << 16;     // +1 in the high half
    } else if (watchdog_caused_reboot()) {
        reason = "reboot";                  // asked for on purpose (picotool, new firmware, factory reset)
    } else {
        reason = "power-on";                // power applied, RUN pin pulled low, or a restart the
                                            // watchdog doesn't report (e.g. picotool -x after flashing)
    }
    watchdog_hw->scratch[S_COUNTS] += 1;        // +1 in the low half

    supervisor_watchdog_on();
    next_button_check = make_timeout_time_ms(BUTTON_CHECK_MS);
}

// Hold BOOTSEL for FACTORY_HOLD_MS: erase the settings and restart.
static void check_button(uint64_t now_us)
{
    if (!bootsel_pressed()) {
        if (held_since_us != 0) {
            printf("[supervisor] BOOTSEL released: nothing done\n");
            held_since_us = 0;
        }
        return;
    }
    if (held_since_us == 0) {
        held_since_us = now_us;
        printf("[supervisor] BOOTSEL held: keep holding %d s to erase the settings\n", FACTORY_HOLD_MS / 1000);
        return;
    }
    if (now_us - held_since_us < FACTORY_HOLD_MS * 1000ull) {
        return;
    }
    printf("[supervisor] factory reset: settings erased, release BOOTSEL to restart\n");
    settings_reset();
    // The boot ROM starts the USB bootloader if BOOTSEL is held at restart,
    // so blink until the button is released, then restart.
    bool on = false;
    while (bootsel_pressed()) {
        watchdog_update();                  // still alive: only waiting for the user
        on = !on;
        led_set(on);
        sleep_ms(100);
    }
    led_set(false);
    printf("[supervisor] released: restarting\n");
    stdio_flush();
    watchdog_reboot(0, 0, 10);              // restart in 10 ms
    while (true) {
        tight_loop_contents();              // wait for it
    }
}

void supervisor_poll(void)
{
    watchdog_update();                      // "still alive": restart the countdown

    uint64_t now = time_us_64();
    // Measure from the first pass on: the gap before it is the start-up, not the loop.
    if (last_poll_us != 0 && now - last_poll_us > max_gap_us) {
        max_gap_us = now - last_poll_us;
    }
    last_poll_us = now;

    if (time_reached(next_button_check)) {
        next_button_check = make_timeout_time_ms(BUTTON_CHECK_MS);
        check_button(now);
    }
}

const char *supervisor_reset_reason(void)
{
    return reason;
}

uint32_t supervisor_boot_count(void)
{
    return BOOTS();
}

uint32_t supervisor_max_loop_ms(void)
{
    return (uint32_t)(max_gap_us / 1000);
}

void supervisor_print(void)
{
    printf("last restart: %s\n", reason);
    printf("restarts since power-on: %lu (watchdog: %lu)\n",
           (unsigned long)BOOTS(), (unsigned long)WATCHDOGS());
    bool running = (watchdog_hw->ctrl & WATCHDOG_CTRL_ENABLE_BITS) != 0;     // read the hardware itself
    printf("watchdog %d ms (%s), longest main-loop pass %lu ms\n", WATCHDOG_MS,
           running ? "running" : "OFF", (unsigned long)supervisor_max_loop_ms());
}

void supervisor_hang(void)
{
    printf("hanging on purpose: the watchdog should restart the Pico in %d s\n", WATCHDOG_MS / 1000);
    stdio_flush();
    while (true) {
        tight_loop_contents();              // never returns, never feeds the watchdog
    }
}
