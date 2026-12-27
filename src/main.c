#include <stdio.h>
#include <stdlib.h>             // atoi()
#include <string.h>             // strcmp()
#include <inttypes.h>           // PRIu32
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"    // the LED lives on the CYW43 WiFi chip
#include "hardware/uart.h"      // the hardware UART blocks uart0 / uart1
#include "hardware/clocks.h"    // clock_get_hz()    (to know the max baud)
#include "wifi.h"
#include "tcp_client.h"
#include "dns_lookup.h"
#include "http_client.h"
#include "ntp_client.h"
#include "tcp_server.h"
#include "web_server.h"
#include "led.h"
#include "temperature.h"
#include "access_point.h"
#include "dhcp_server.h"
#include "dns_server.h"
#include "settings.h"
#include "supervisor.h"
#include "ota.h"
#include "board_pins.h"         // every pin and address (the UART test port is there too)
#include "i2c_bus.h"
#include "crc8.h"
#include "lcd2004.h"
#include "ui_lcd.h"
#include "scd4x.h"

#define SHELL_LINE_MAX 41  //  longest command we accept,40 characters + terminating '\0'

#define AP_AT_BOOT   1          // 1 = start the Pico's own network at power-up (for use without a router)

static uint32_t uart_baud = TEST_BAUD;  // the baud the UART is ACTUALLY running at

static void test_uart_init(void)
{
    uart_baud = uart_init(TEST_UART, TEST_BAUD);        // 8N1 by default; returns actual baud
    gpio_set_function(TEST_TX_PIN, GPIO_FUNC_UART);     // hand the TX pin to the UART
    gpio_set_function(TEST_RX_PIN, GPIO_FUNC_UART);     // hand the RX pin to the UART
    gpio_pull_up(TEST_RX_PIN);                          // idle UART line is HIGH; stops a floating/pulled-down
                                                        // RX from looking like a "break" when no wire is connected

    // Internal loopback starts OFF: bytes leave on TX and come back on RX through a jumper wire.
    // "loop on" switches the inside-the-chip shortcut back on.
}

// Internal loopback = the LBE bit in the UART's control register (CR).
static void loopback_set(bool on)
{
    if (on) {
        hw_set_bits(&uart_get_hw(TEST_UART)->cr, UART_UARTCR_LBE_BITS);     // bit = 1
    } else {
        hw_clear_bits(&uart_get_hw(TEST_UART)->cr, UART_UARTCR_LBE_BITS);   // bit = 0
    }
    if (on) {
        printf("internal loopback ON (no wire needed)\n");
    } else {
        printf("internal loopback OFF (needs a wire GP%d -> GP%d)\n", TEST_TX_PIN, TEST_RX_PIN);
    }
}

// Send text out of the UART, read it back, and time the round trip.
static void uart_loopback_test(const char *text)
{
    size_t n = strlen(text);
    char rx[SHELL_LINE_MAX];
    size_t got = 0;

    // throw away bytes left over from before (e.g. noise while plugging the wire in)
    int old = 0;
    while (uart_is_readable(TEST_UART)) {
        uart_getc(TEST_UART);
        old++;
    }
    if (old > 0) {
        printf("(discarded %d old byte(s))\n", old);
    }

    // Timeout must scale with baud: one byte takes 10 bits / baud seconds.
    // At 300 baud that's 33 ms, so a fixed 10 ms timeout would give up too early.
    uint32_t byte_us = 10u * 1000000u / uart_baud;
    uint32_t timeout_us = 2 * byte_us + 1000;           // two byte-times + 1 ms slack

    absolute_time_t t0 = get_absolute_time();
    uart_puts(TEST_UART, text);

    // collect the echoed bytes; give up if nothing arrives within the timeout
    while (got < n && got < SHELL_LINE_MAX - 1 && uart_is_readable_within_us(TEST_UART, timeout_us)) {
        rx[got] = uart_getc(TEST_UART);
        got++;
    }
    int64_t took_us = absolute_time_diff_us(t0, get_absolute_time());
    rx[got] = '\0';

    // theory: 10 bits per byte (start + 8 data + stop)
    // multiply BEFORE dividing so integer division doesn't throw away precision
    int64_t expected_us = (int64_t)n * 10 * 1000000 / uart_baud;

    printf("sent %u bytes, got %u back: '%s'\n", (unsigned)n, (unsigned)got, rx);
    printf("took %" PRId64 " us (theory %" PRId64 " us at %" PRIu32 " baud)\n",
           took_us, expected_us, uart_baud);
}

// Change the baud rate while running
static void set_baud(const char *arg)
{
    int requested = atoi(arg);   // "abc" -> 0, "-5" -> -5
    uint32_t max_baud = clock_get_hz(clk_peri) / 16;   // UART needs 16 clocks per bit

    if (requested <= 0 || (uint32_t)requested > max_baud) {
        printf("bad baud '%s' (use 1..%" PRIu32 ")\n", arg, max_baud);
        return;
    }

    uart_baud = uart_set_baudrate(TEST_UART, (uint)requested);   // returns what it really got
    float err = 100.0f * ((float)uart_baud - (float)requested) / (float)requested;
    printf("requested %d baud, actual %" PRIu32 " baud (%+.2f%%)\n", requested, uart_baud, err);
}

// "lcd print <row> <text>": arg is everything after "lcd print ", e.g. "2 Hello".
// The shell counts rows 1..4 like a person does; the driver counts 0..3 like C arrays do.
static void lcd_print_command(const char *arg)
{
    char row_char = arg[0];                         // '1'..'4' (a character, not a number)
    bool row_ok = row_char >= '1' && row_char <= '4';
    bool end_ok = arg[1] == ' ' || arg[1] == '\0';  // one digit, then a space or nothing
    if (!row_ok || !end_ok) {
        printf("use: lcd print <row 1-4> <text>\n");
        return;
    }
    int row = row_char - '1';                       // '1' - '1' = 0 ... '4' - '1' = 3
    const char *text = (arg[1] == ' ') ? arg + 2 : "";  // no text = blank the row
    int err = lcd_printf(row, "%s", text);
    if (err != 0) {
        printf("lcd print: %s\n", i2c_bus_error_text(err));
    } else if (strlen(text) > LCD_COLS) {
        printf("lcd print: only the first %d characters fit\n", LCD_COLS);
    }
}

// "lcd symbols": every special character, in the kind of text the monitor will show.
static void lcd_symbols_demo(void)
{
    lcd_printf(0, "CO" LCD_SUB2 "  21.4" LCD_DEGREE "C  " LCD_MICRO "g/m" LCD_SUP3);
    lcd_printf(1, "CO" LCD_SUB2 " %d ppm " LCD_UP, 415);
    lcd_printf(2, "PM2.5 %d " LCD_MICRO "g/m" LCD_SUP3 " " LCD_DOWN, 12);
    lcd_printf(3, "rising " LCD_UP "  falling " LCD_DOWN);
}

// "scd settings": print the CO2 sensor's settings as it holds them right now.
static void scd_settings_print(void)
{
    scd4x_settings_t s;
    int err = scd4x_get_settings(&s);
    if (err != 0) {
        printf("scd settings: %s\n", i2c_bus_error_text(err));
        return;
    }
    printf("scd40 temperature offset %.2f C, altitude %u m, self-calibration %s\n",
           s.temp_offset_c, s.altitude_m, s.asc_on ? "on" : "off");
}

// "scd offset 4.5": strtof() reads a number from the text. end is set to the first character
// it didn't use: if that is the start (nothing read) or not the end of the text ('\0'),
// the input wasn't a plain number ("abc", "4.5x"). atof() couldn't tell "0" from "abc".
static void scd_offset_command(const char *arg)
{
    char *end;
    float c = strtof(arg, &end);
    if (end == arg || *end != '\0') {
        printf("scd offset: give degrees C, e.g. scd offset 4.0\n");
        return;
    }
    int err = scd4x_set_temp_offset(c);
    printf("scd offset %.2f C: %s\n", c,
           err == 0 ? "set (scd save keeps it after a power cut)" : i2c_bus_error_text(err));
}

// "scd altitude 90": the same check, with strtol() for a whole number (base 10).
static void scd_altitude_command(const char *arg)
{
    char *end;
    long m = strtol(arg, &end, 10);
    if (end == arg || *end != '\0' || m < 0) {
        printf("scd altitude: give metres, e.g. scd altitude 90\n");
        return;
    }
    int err = scd4x_set_altitude((unsigned)m);
    printf("scd altitude %ld m: %s\n", m,
           err == 0 ? "set (scd save keeps it after a power cut)" : i2c_bus_error_text(err));
}

// Called once a full line has been typed. cmd is a normal C string, e.g. "led on".
static void handle_command(const char *cmd)
{
    if (strcmp(cmd, "help") == 0) {
        printf("commands: help, led toggle, status, uart <text>, baud <number>, loop on, loop off, scan, wifi, connect, disconnect, drop, pm on, pm off, server <ip or name>, send <text>, lookup <name>, get <host/path>, ntp, time, temp, ap on, ap off, settings, settings reset, forget, health, hang, ota, i2c scan, lcd on, lcd off, lcd blink, lcd init, lcd char <c>, lcd print <row 1-4> <text>, lcd clear, lcd symbols, ui splash, ui redraw, ui count on, ui count off, scd init, scd serial, scd test, scd start, scd stop, scd print on, scd print off, scd settings, scd offset <C>, scd altitude <m>, scd save, scd reload\n");
    } else if(strcmp(cmd,"led toggle") == 0){
        led_set(!led_get());
        printf("LED Changed to %s position\n",led_get() ? "ON" : "OFF");
    } else if (strcmp(cmd, "status") == 0) {
        uint32_t uptime_ms = to_ms_since_boot(get_absolute_time());
        printf("uptime %" PRIu32 " ms, LED %s, UART %" PRIu32 " baud\n",
               uptime_ms, led_get() ? "ON" : "OFF", uart_baud);
    } else if (strncmp(cmd, "uart ", 5) == 0) {
        uart_loopback_test(cmd + 5);    // cmd + 5 = the text after "uart "
    } else if (strncmp(cmd, "baud ", 5) == 0) {
        set_baud(cmd + 5);              // cmd + 5 = the number after "baud "
    } else if (strcmp(cmd, "loop on") == 0) {
        loopback_set(true);
    } else if (strcmp(cmd, "loop off") == 0) {
        loopback_set(false);
    } else if (strcmp(cmd, "scan") == 0) {
        wifi_scan();
    } else if (strcmp(cmd, "wifi") == 0) {
        wifi_info();
    } else if (strcmp(cmd, "connect") == 0) {
        wifi_start();
    } else if (strcmp(cmd, "disconnect") == 0) {
        wifi_stop();
    } else if (strcmp(cmd, "drop") == 0) {
        wifi_drop();
    } else if (strcmp(cmd, "pm on") == 0) {
        wifi_power_save(true);
    } else if (strcmp(cmd, "pm off") == 0) {
        wifi_power_save(false);
    } else if (strncmp(cmd, "server ", 7) == 0) {
        tcp_client_set_server(cmd + 7); // cmd + 7 = the IP address or name after "server "
    } else if (strncmp(cmd, "lookup ", 7) == 0) {
        dns_lookup_start(cmd + 7, NULL); // NULL = just print the result
    } else if (strncmp(cmd, "get ", 4) == 0) {
        http_get(cmd + 4);              // cmd + 4 = the address after "get "
    } else if (strcmp(cmd, "ntp") == 0) {
        ntp_sync();
    } else if (strcmp(cmd, "time") == 0) {
        ntp_print_time();
    } else if (strcmp(cmd, "health") == 0) {
        supervisor_print();
    } else if (strcmp(cmd, "hang") == 0) {
        supervisor_hang();
    } else if (strcmp(cmd, "ota") == 0) {
        ota_print();
    } else if (strcmp(cmd, "i2c scan") == 0) {
        i2c_bus_scan(LCD_I2C);          // the LCD's bus
        i2c_bus_scan(SENSOR_I2C);       // the sensors' bus
    } else if (strcmp(cmd, "lcd on") == 0) {
        lcd_backlight(true);
    } else if (strcmp(cmd, "lcd off") == 0) {
        lcd_backlight(false);
    } else if (strcmp(cmd, "lcd blink") == 0) {
        lcd_blink(10);                  // 10 toggles, one a second: watch the backlight
    } else if (strcmp(cmd, "lcd init") == 0) {
        lcd_init();                     // start-up again: blank screen
    } else if (strncmp(cmd, "lcd char ", 9) == 0 && cmd[9] != '\0') {
        int err = lcd_putc(cmd[9]);     // cmd[9] = the first character after "lcd char "
        printf("lcd char '%c': %s\n", cmd[9], i2c_bus_error_text(err));
    } else if (strncmp(cmd, "lcd print ", 10) == 0) {
        lcd_print_command(cmd + 10);    // cmd + 10 = "<row> <text>"
    } else if (strcmp(cmd, "lcd clear") == 0) {
        lcd_clear();
    } else if (strcmp(cmd, "lcd symbols") == 0) {
        lcd_symbols_demo();
    } else if (strcmp(cmd, "ui splash") == 0) {
        ui_splash();
    } else if (strcmp(cmd, "ui redraw") == 0) {
        ui_redraw();                    // after lcd commands wrote to the screen directly
    } else if (strcmp(cmd, "ui count on") == 0) {
        ui_counter(true);
    } else if (strcmp(cmd, "ui count off") == 0) {
        ui_counter(false);
    } else if (strcmp(cmd, "scd init") == 0) {
        scd4x_init();
    } else if (strcmp(cmd, "scd serial") == 0) {
        uint64_t serial;
        int err = scd4x_read_serial(&serial);
        if (err == 0) {
            printf("scd40 serial number 0x%012llx\n", (unsigned long long)serial);
        } else {
            printf("scd serial: %s\n", i2c_bus_error_text(err));
        }
    } else if (strcmp(cmd, "scd test") == 0) {
        scd4x_stress_test(100);         // about 1.5 s; the watchdog allows 5 s
    } else if (strcmp(cmd, "scd start") == 0) {
        scd4x_start();
    } else if (strcmp(cmd, "scd stop") == 0) {
        scd4x_stop();
    } else if (strcmp(cmd, "scd print on") == 0) {
        scd4x_print_readings(true);
    } else if (strcmp(cmd, "scd print off") == 0) {
        scd4x_print_readings(false);
    } else if (strcmp(cmd, "scd settings") == 0) {
        scd_settings_print();
    } else if (strncmp(cmd, "scd offset ", 11) == 0) {
        scd_offset_command(cmd + 11);   // cmd + 11 = the number after "scd offset "
    } else if (strncmp(cmd, "scd altitude ", 13) == 0) {
        scd_altitude_command(cmd + 13);
    } else if (strcmp(cmd, "scd save") == 0) {
        int err = scd4x_save_settings();
        printf("scd save: %s\n", err == 0 ? "settings saved in the sensor" : i2c_bus_error_text(err));
    } else if (strcmp(cmd, "scd reload") == 0) {
        int err = scd4x_reload_settings();
        printf("scd reload: %s\n", err == 0 ? "saved settings loaded" : i2c_bus_error_text(err));
    } else if (strcmp(cmd, "settings") == 0) {
        settings_print();
    } else if (strcmp(cmd, "settings reset") == 0) {
        if (settings_reset()) {
            wifi_stop();
            wifi_start();                       // back to the compiled-in network, if there is one
        }
    } else if (strcmp(cmd, "forget") == 0) {
        settings_t none = { 0 };                // every field zero: no home network
        if (settings_save(&none)) {
            wifi_stop();
            printf("home network forgotten (set a new one from the Pico's own network)\n");
        }
    } else if (strcmp(cmd, "ap on") == 0) {
        ap_start();
    } else if (strcmp(cmd, "ap off") == 0) {
        ap_stop();
    } else if (strcmp(cmd, "temp") == 0) {
        uint16_t raw = temperature_read_raw();      // read once, then show it three ways
        printf("chip temperature %.1f C (ADC %u of 4095 = %.4f V)\n",
               temperature_raw_to_c(raw), raw, raw * 3.3f / 4096.0f);
    } else if (strncmp(cmd, "send ", 5) == 0) {
        tcp_client_send(cmd + 5);       // cmd + 5 = the text after "send "
    } else {
        printf("unknown command '%s' (type help)\n", cmd);
    }
}

int main()
{
    supervisor_init();          // watchdog on, and remember why we (re)started
    stdio_init_all();

    settings_init();            // saved home network (or the defaults)
    bool wifi_ok = wifi_init();
    if (!wifi_ok) {
        printf("wifi_init failed\n");
    }
    led_set(false);
    test_uart_init();
    temperature_init();
    crc8_self_test();           // the sensors' checksum must be right before we trust any reading
    i2c_bus_init(LCD_I2C, LCD_SDA_PIN, LCD_SCL_PIN, LCD_I2C_HZ);
    // The sensor bus is done in software: the SCD40 module must be woken with address-only
    // transfers (see scd4x.c), which the I2C controller can't send.
    i2c_bus_init_soft(SENSOR_I2C, SENSOR_SDA_PIN, SENSOR_SCL_PIN, SENSOR_I2C_HZ);
    lcd_init();                 // backlight on, blank screen
    scd4x_init();               // CO2 sensor: stop old measurement; scd4x_poll() does the rest
    ui_init();                  // empty shadow screen
    ui_splash();                // name + which sensors answered (sent by ui_poll)
    if (wifi_ok) {
        tcp_server_start();         // wait for clients on port 4242
        web_server_start();         // and for browsers on port 80
        ota_start();                // and for new firmware on port 4243
        wifi_start();               // connect at boot; wifi_poll() keeps it connected
#if AP_AT_BOOT
        ap_start();                 // and open our own network next to it
#endif
    }

    char line[SHELL_LINE_MAX];        // the characters typed so far
    int len = 0;                // how many are in line[]
    bool line_overflow = false; // will change if we exceed terminal text limit

    printf(">>> ");
    // remember whether the last character was CR
    bool last_cr_was = false;

    while (true) {

        supervisor_poll();          // feed the watchdog: if this stops, the Pico restarts
        wifi_poll();                // never blocks; runs every pass of the loop
        tcp_client_poll();          // never blocks either
        dns_lookup_poll();          // nor this
        http_client_poll();
        ntp_client_poll();
        tcp_server_poll();
        web_server_poll();
        dhcp_server_poll();
        dns_server_poll();
        ota_poll();
        lcd_poll();
        scd4x_poll();               // CO2 sensor: a few ms at most, once a second
        ui_poll();                  // sends only the characters that changed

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

                if (len < SHELL_LINE_MAX - 1) {
                    line[len++] = (char)c;
                    putchar(c);
                }
                else {
                    // More than 40 characters entered
                    line_overflow = true;
                    len = 0;
                    line[0] = '\0';

                    // Clear terminal screen
                    printf("\033[2J\033[H"); // ANSI sequence to clear terminal
                    printf("\nExceeding 40 character limit!\r\n");
                    printf("Command cleared. Press Enter to continue.\r\n");
                }
            }
        }
    } // end of main while loop
} // end of int main()