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

    while (true) {
        // Look for one character from the PC. Timeout 0 = don't wait.
        int c = getchar_timeout_us(0);

        if (c == PICO_ERROR_TIMEOUT) {
            sleep_ms(1);        // nothing typed; other jobs could run here
            continue;
        }

        if (c == '\r' || c == '\n') {
            // Enter pressed: finish the string and run it
            if (len > 0) {
                line[len] = '\0';
                printf("\n");
                handle_command(line);
                len = 0;
                printf("> ");
            }
        // backspace handling (ASCII 8 or 127)
        else if (c == 8 || c == 127) {
            if (len > 0) {
                len--;
                // Erase character from terminal screen
                printf("\b \b");
            }
        }
        } else if (len < LINE_MAX - 1) {
            // a normal character: store it and echo it back so you can see what you type
            line[len] = (char)c;
            len++;
            putchar(c);
        }
    }
}
