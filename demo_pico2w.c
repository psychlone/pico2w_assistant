#include <stdio.h>
#include <string.h>             // strcmp()
#include <inttypes.h>           // PRIu32
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"    // the LED lives on the CYW43 WiFi chip (Lesson 1)

#define LINE_MAX 32             // longest command we accept, including the final '\0'

static bool led_on = false;

static void led_set(bool on)
{
    led_on = on;
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

// Called once a full line has been typed. cmd is a normal C string, e.g. "led on".
static void handle_command(const char *cmd)
{
    if (strcmp(cmd, "help") == 0) {
        printf("commands: help, led toggle, status\n");
    } else if(strcmp(cmd,"led toggle") == 0){
        led_set(!led_on);
        printf("LED Changed to %s position\n",led_on ? "ON" : "OFF");
    } else if (strcmp(cmd, "status") == 0) {
        uint32_t uptime_ms = to_ms_since_boot(get_absolute_time());
        printf("uptime %" PRIu32 " ms, LED %s\n", uptime_ms, led_on ? "ON" : "OFF");
    } else {
        printf("unknown command '%s' (type help)\n", cmd);
    }
}

int main()
{
    stdio_init_all();

    if (cyw43_arch_init() != 0) {
        printf("cyw43_arch_init failed\n");
    }
    led_set(false);

    char line[LINE_MAX];        // the characters typed so far
    int len = 0;                // how many are in line[]
    
    printf(">>> ");
    // remember what last CR was
    bool last_cr_was = false;

    while (true) {

        int c = getchar_timeout_us(0);

        if (c == PICO_ERROR_TIMEOUT) {
            sleep_ms(1);
            continue;
        }

        // Handle Enter (CR or LF)
        if (c == '\r' || c == '\n') {

            // Ignore LF immediately following CR
            if (c == '\n' && last_cr_was) {
                last_cr_was = false;
                continue;
            }

            last_cr_was = (c == '\r');

            printf("\r\n");

            // Execute completed command
            if (len > 0) {
                line[len] = '\0';
                handle_command(line);
            }

            // Reset input buffer
            len = 0;
            line[0] = '\0';

            printf("> ");
        }

        else {

            last_cr_was = false;

            // Handle Backspace (ASCII 8 or 127)
            if (c == 8 || c == 127) {

                if (len > 0) {
                    len--;
                    line[len] = '\0';

                    printf("\b \b");
                }
            }

            // Handle normal characters
            else if (c >= 32 && c <= 126 &&
                     len < LINE_MAX - 1) {

                line[len++] = (char)c;
                putchar(c);
            }
        }
    }
}
