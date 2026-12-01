#include <stdio.h>
#include<stdint.h>
#include <inttypes.h>
#include "pico/stdlib.h"


// Timer Configuration
#define INTERVAL_MS 1000
#define TOLERANCE_MS 0


int main()
{
    stdio_init_all();

    
    //initialize counter
    uint32_t counter = 0;
    
    // main loop
    while (true) {
        
        // Keep Checking for usb Connection
        while(!stdio_usb_connected()){
            sleep_ms(50);
        }
        printf("RP2350 Booted Successfully!\n");
        
        // Timer Begins here
        absolute_time_t start_time = get_absolute_time();
        absolute_time_t next_wake = delayed_by_ms(start_time,INTERVAL_MS);
        
        
        // second main loop
        while (stdio_usb_connected()){
            printf("USB Connected!\n");
            // wait for first timer deadline
            sleep_until(next_wake);
            absolute_time_t now = get_absolute_time();

            int64_t lateness_ms = absolute_time_diff_us(next_wake,now);
            
            //counter increament
            counter++;

            // elapsed time (exact multiples of 1000)
            uint32_t scheduled_ms = counter * INTERVAL_MS;

            if (lateness_ms > TOLERANCE_MS || lateness_ms < -1000){
                printf("WARNING: Timer Unsynchronised!\n");
                printf("Late by: %" PRId64 " us\n",lateness_ms);
            }
            // print counter & scheduled time
            printf("#%" PRIu32 " t=%" PRIu32 "ms\n",counter, scheduled_ms);

            //advance to next time
            next_wake = delayed_by_ms(next_wake, INTERVAL_MS);

        }
        printf("USB DISCONNECTED!\n");
    }
}
