#include <stdio.h>
#include<stdint.h>
#include <inttypes.h>
#include "pico/stdlib.h"


// Timer Configuration
#define INTERVAL_MS 1000
#define TOLERANCE_US 0

// shared between the timer callback (interrupt) and main loop
static volatile uint32_t counter = 0;
static volatile int32_t lateness_us = 0;
static absolute_time_t start_time;

// runs in the timer interrupt every INTERVAL_MS, USB or not
static bool timer_and_counter(repeating_timer_t *rt){
    //counter increament
    counter++;

    // when this tick should have happened vs when it actually did
    absolute_time_t expected = delayed_by_ms(start_time, counter * INTERVAL_MS);
    lateness_us = (int32_t)absolute_time_diff_us(expected, get_absolute_time());

    return true;    // keep repeating
}


int main()
{
    stdio_init_all();

    // Timer Begins here (negative delay = fixed rate, no drift)
    start_time = get_absolute_time();
    repeating_timer_t timer;
    add_repeating_timer_ms(-INTERVAL_MS, timer_and_counter, NULL, &timer);

    uint32_t last_printed = 0;
    bool was_connected = false;

    // main loop: printing only
    while (true) {
        bool connected = stdio_usb_connected();

        if (connected && !was_connected){
            printf("RP2350 Booted Successfully!\n");
            printf("USB Connected!\n");
        }
        was_connected = connected;

        uint32_t count = counter;
        int32_t late = lateness_us;

        if (count != last_printed){
            last_printed = count;

            if (connected){
                // elapsed time (exact multiples of 1000)
                uint32_t scheduled_ms = count * INTERVAL_MS;

                if (late > TOLERANCE_US || late < -1000){
                    printf("WARNING: Timer Unsynchronised!\n");
                    printf("Late by: %" PRId32 " us\n", late);
                }
                // print counter & scheduled time
                printf("#%" PRIu32 " t=%" PRIu32 "ms\n", count, scheduled_ms);
            }
        }

        sleep_ms(10);
    }
}
