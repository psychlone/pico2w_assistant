#include <stdio.h>
#include <string.h>             // strcmp()
#include <inttypes.h>           // PRIu32
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"    // the LED lives on the CYW43 WiFi chip (Lesson 1)
#include "hardware/uart.h"      // the hardware UART blocks uart0 / uart1 (Lesson 2B)

#define LINE_MAX 41  //  longest command we accept,40 characters + terminating '\0'

// Lesson 2B: a real hardware UART
#define TEST_UART    uart1      // uart0 is reserved for stdio-over-UART later
#define TEST_TX_PIN  4          // GP4 = UART1 TX
#define TEST_RX_PIN  5          // GP5 = UART1 RX
#define TEST_BAUD    115200

static bool led_on = false;

static void led_set(bool on)
{
    led_on = on;
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

static void test_uart_init(void)
{
    uart_init(TEST_UART, TEST_BAUD);                    // 8N1 by default
    gpio_set_function(TEST_TX_PIN, GPIO_FUNC_UART);     // hand GP4 to the UART
    gpio_set_function(TEST_RX_PIN, GPIO_FUNC_UART);     // hand GP5 to the UART

    // Internal loopback: TX is connected to RX INSIDE the chip, so no wire is needed.
    hw_set_bits(&uart_get_hw(TEST_UART)->cr, UART_UARTCR_LBE_BITS);
}

// Send text out of the UART, read it back, and time the round trip.
static void uart_loopback_test(const char *text)
{
    size_t n = strlen(text);
    char rx[LINE_MAX];
    size_t got = 0;

    absolute_time_t t0 = get_absolute_time();
    uart_puts(TEST_UART, text);

    // collect the echoed bytes; give up if nothing arrives for 10 ms
    while (got < n && uart_is_readable_within_us(TEST_UART, 10000)) {
        rx[got] = uart_getc(TEST_UART);
        got++;
    }
    int64_t took_us = absolute_time_diff_us(t0, get_absolute_time());
    rx[got] = '\0';

    // theory: 10 bits per byte (start + 8 data + stop)
    int64_t expected_us = (int64_t)n * 10 * 1000000 / TEST_BAUD;

    printf("sent %u bytes, got %u back: '%s'\n", (unsigned)n, (unsigned)got, rx);
    printf("took %" PRId64 " us (theory %" PRId64 " us at %d baud)\n", took_us, expected_us, TEST_BAUD);
}

// Called once a full line has been typed. cmd is a normal C string, e.g. "led on".
static void handle_command(const char *cmd)
{
    if (strcmp(cmd, "help") == 0) {
        printf("commands: help, led toggle, status, uart <text>\n");
    } else if(strcmp(cmd,"led toggle") == 0){
        led_set(!led_on);
        printf("LED Changed to %s position\n",led_on ? "ON" : "OFF");
    } else if (strcmp(cmd, "status") == 0) {
        uint32_t uptime_ms = to_ms_since_boot(get_absolute_time());
        printf("uptime %" PRIu32 " ms, LED %s\n", uptime_ms, led_on ? "ON" : "OFF");
    } else if (strncmp(cmd, "uart ", 5) == 0) {
        uart_loopback_test(cmd + 5);    // cmd + 5 = the text after "uart "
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
    test_uart_init();

    char line[LINE_MAX];       // the characters typed so far
    int len = 0;                // how many are in line[]
    bool line_overflow = false; // will change if we exceed terminal text limit
    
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

        if (line_overflow) {
            // Discard the oversized command
            line_overflow = false;
        }
        else if (len > 0) {
            line[len] = '\0';
            handle_command(line);
        }

        // Reset input buffer
        len = 0;
        line[0] = '\0';

        printf(">>> ");
    }
    else {
        last_cr_was = false;

        // Ignore everything until Enter after overflow
        if (line_overflow) {
            continue;
        }

        // Handle Backspace
        if (c == 8 || c == 127) {

            if (len > 0) {
                len--;
                line[len] = '\0';
                printf("\b \b");
            }
        }

        // Handle normal characters
        else if (c >= 32 && c <= 126) {

            if (len < LINE_MAX - 1) {
                line[len++] = (char)c;
                putchar(c);
            }
            else {
                // More than 40 characters entered
                line_overflow = true;
                len = 0;
                line[0] = '\0';

                // Clear terminal screen
                printf("\033[2J \033[H"); //ANSI Sequence to clear terminal
                printf("\nExceeding 40 character limit!\r\n");
                printf("Command cleared. Press Enter to continue.\r\n");
            }
        }
    }
    } // end of main while loop
}// end of int main()
