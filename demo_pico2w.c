#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>
#include "pico/stdlib.h"
#include "hardware/sync.h"      // save_and_disable_interrupts / restore_interrupts
#include "pico/cyw43_arch.h"    // driver for the CYW43439 WiFi chip (the LED lives on it)


// Timer Configuration
#define INTERVAL_MS     1000    // counter + print period
#define LED_INTERVAL_MS 250     // LED toggle period
#define TOLERANCE_US    100     // interrupt latency is a few us; warn above this
#define GREETING_DELAY_MS 100   // the PC purges its receive buffer just after it opens the port

// shared between the timer callbacks (interrupts) and the main loop
static volatile uint32_t counter = 0;
static volatile uint32_t tick_ms = 0;       // MEASURED time of the latest tick
static volatile int32_t  lateness_us = 0;
static volatile bool     led_due = false;   // flag: "time to toggle the LED"
static absolute_time_t   expected_tick;     // when the next tick should happen

// runs in the timer interrupt every INTERVAL_MS, USB or not
static bool tick_callback(repeating_timer_t *rt)
{
    absolute_time_t now = get_absolute_time();

    counter++;
    tick_ms = to_ms_since_boot(now);
    lateness_us = (int32_t)absolute_time_diff_us(expected_tick, now);

    // advance the deadline by adding to the previous one (no overflow, no drift)
    expected_tick = delayed_by_ms(expected_tick, INTERVAL_MS);

    return true;    // keep repeating
}

// runs in the timer interrupt every LED_INTERVAL_MS.
// Only sets a flag: the CYW43 driver must NOT be called from an interrupt.
static bool led_callback(repeating_timer_t *rt)
{
    led_due = true;
    return true;
}


int main()
{
    stdio_init_all();

    // power the CYW43, upload its firmware, start the driver. 0 = success.
    int wifi_err = cyw43_arch_init();
    bool led_ok = (wifi_err == 0);

    // measure how long an LED write takes (it is an SPI message, not a register write).
    // The 1st call is slow: the driver only powers the chip and uploads its firmware
    // on the first real command ("lazy init").
    int64_t led_first_us = -1;
    int64_t led_next_us = -1;
    if (led_ok) {
        absolute_time_t t0 = get_absolute_time();
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0);
        absolute_time_t t1 = get_absolute_time();
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0);
        absolute_time_t t2 = get_absolute_time();
        led_first_us = absolute_time_diff_us(t0, t1);
        led_next_us = absolute_time_diff_us(t1, t2);
    }

    // static: the SDK keeps using these structs for as long as the timers run
    static repeating_timer_t tick_timer;
    static repeating_timer_t led_timer;

    // negative delay = fixed rate (measured start-to-start), no drift
    expected_tick = delayed_by_ms(get_absolute_time(), INTERVAL_MS);
    bool tick_ok = add_repeating_timer_ms(-INTERVAL_MS, tick_callback, NULL, &tick_timer);
    bool led_timer_ok = add_repeating_timer_ms(-LED_INTERVAL_MS, led_callback, NULL, &led_timer);

    uint32_t last_printed = 0;
    bool was_connected = false;
    bool boot_reported = false;
    bool led_on = false;
    bool greeting_pending = false;
    absolute_time_t greeting_at = nil_time;

    // main loop: does the slow work (USB printing, LED over SPI)
    while (true) {
        bool connected = stdio_usb_connected();

        // rising edge: a terminal just opened the port. Don't greet yet:
        // text sent in the first few ms gets thrown away by the PC.
        if (connected && !was_connected) {
            greeting_pending = true;
            greeting_at = make_timeout_time_ms(GREETING_DELAY_MS);
        }
        was_connected = connected;

        if (greeting_pending && connected && time_reached(greeting_at)) {
            greeting_pending = false;
            if (!boot_reported) {
                printf("RP2350 booted, %" PRIu32 " ms ago\n", to_ms_since_boot(get_absolute_time()));
                printf("cyw43_arch_init: %s (code %d)\n", led_ok ? "OK" : "FAILED", wifi_err);
                printf("LED write: first %" PRId64 " us, next %" PRId64 " us\n", led_first_us, led_next_us);
                printf("timers: tick %s, led %s\n", tick_ok ? "OK" : "FAILED", led_timer_ok ? "OK" : "FAILED");
                boot_reported = true;
            }
            printf("USB connected\n");
        }

        // critical section: take a consistent snapshot of everything the interrupts write
        uint32_t irq = save_and_disable_interrupts();
        uint32_t count = counter;
        uint32_t t_ms = tick_ms;
        int32_t late = lateness_us;
        bool toggle = led_due;
        led_due = false;
        restore_interrupts(irq);

        if (toggle && led_ok) {
            led_on = !led_on;
            cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led_on);
        }

        if (count != last_printed) {
            if (connected) {
                if (count - last_printed > 1) {
                    printf("WARNING: missed %" PRIu32 " tick(s)\n", count - last_printed - 1);
                }
                printf("#%" PRIu32 " t=%" PRIu32 " ms late=%" PRId32 " us%s\n",
                       count, t_ms, late, late > TOLERANCE_US ? "  <-- WARNING: late" : "");
            }
            last_printed = count;
        }

        sleep_ms(1);
    }
}
