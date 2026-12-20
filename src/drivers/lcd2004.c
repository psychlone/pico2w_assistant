#include <stdio.h>
#include <stdarg.h>             // va_list: functions that take "..." like printf
#include <string.h>             // strlen()
#include "pico/stdlib.h"

#include "lcd2004.h"
#include "i2c_bus.h"
#include "board_pins.h"

// ---------------------------------------------------------------------------------------
// The backpack's 8 output pins (P0..P7) and what each one is soldered to on the LCD:
//
//   bit:   7    6    5    4    3          2    1    0
//   pin:   D7   D6   D5   D4   backlight  EN   RW   RS
//
// - D4..D7: 4 of the LCD's 8 data lines. Only 4 are wired, so every byte for the LCD
//   travels as two halves ("nibbles") of 4 bits.
// - EN (enable): the LCD reads D4..D7 when EN goes from 1 back to 0.
// - RW (read/write): 0 = we write to the LCD. We never read, so it always stays 0.
// - RS (register select): 0 = the byte is a command (clear, move cursor...), 1 = a character.
// - backlight: 1 = a transistor on the backpack switches the LED backlight on.
//
// In C, (1u << 3) is "1 shifted left 3 places" = binary 0000 1000 = bit 3. The "u" makes it
// unsigned. Naming each bit this way is the same idea as GPIO_PIN_3 in the STM32 HAL.
// ---------------------------------------------------------------------------------------
#define PCF_RS          (1u << 0)
#define PCF_RW          (1u << 1)
#define PCF_EN          (1u << 2)
#define PCF_BACKLIGHT   (1u << 3)

// ---------------------------------------------------------------------------------------
// HD44780 commands (sent with RS = 0). Each is one byte: the highest 1-bit says which
// command it is, the bits below it are that command's options.
// ---------------------------------------------------------------------------------------
#define LCD_CLEAR           0x01    // blank every character, cursor to the top left (slow: 1.52 ms)
#define LCD_HOME            0x02    // cursor to the top left, text unchanged (slow: 1.52 ms)
#define LCD_ENTRY_MODE      0x06    // 0000 0110: after each character move the cursor right, don't scroll
#define LCD_DISPLAY_OFF     0x08    // 0000 1000: display, cursor and blink all off
#define LCD_DISPLAY_ON      0x0C    // 0000 1100: display on, cursor off, blink off
#define LCD_FUNCTION_SET    0x28    // 0010 1000: 4-bit bus, 2 "lines" (= 4 rows on a 2004), 5x8 dots
#define LCD_SET_ADDRESS     0x80    // 1aaa aaaa: move the cursor to display memory address aaaaaaa
#define LCD_SET_CGRAM       0x40    // 01aa aaaa: move to character-shape memory address aaaaaa

// Where each row starts in the LCD's display memory.
// Inside, the HD44780 has 2 lines of 40 characters: line 1 at 0x00..0x27, line 2 at 0x40..0x67.
// A 20 x 4 screen shows each line folded in two:
//   row 0 = line 1, first half  (0x00)       row 2 = line 1, second half (0x00 + 20 = 0x14)
//   row 1 = line 2, first half  (0x40)       row 3 = line 2, second half (0x40 + 20 = 0x54)
// That's why text running off the end of row 0 carries on in row 2, not row 1.
static const uint8_t row_start[LCD_ROWS] = { 0x00, 0x40, 0x14, 0x54 };

// ---------------------------------------------------------------------------------------
// Our own characters. Each is 8 rows of 5 dots: one byte per row, using the low 5 bits
// (bit 4 = left dot, bit 0 = right dot). Written in binary (0b...) so you can see the shape.
// ---------------------------------------------------------------------------------------
static const uint8_t glyph_sub2[8] = {     // a small "2" low down, for CO2
    0b00000,
    0b00000,
    0b00000,
    0b01100,        //  ##
    0b00010,        //    #
    0b00100,        //   #
    0b01000,        //  #
    0b01110,        //  ###
};
static const uint8_t glyph_sup3[8] = {     // a small "3" high up, for m3
    0b01100,        //  ##
    0b00010,        //    #
    0b00100,        //   #
    0b00010,        //    #
    0b01100,        //  ##
    0b00000,
    0b00000,
    0b00000,
};
static const uint8_t glyph_up[8] = {       // trend: rising
    0b00100,        //   #
    0b01110,        //  ###
    0b10101,        // # # #
    0b00100,        //   #
    0b00100,
    0b00100,
    0b00100,
    0b00000,
};
static const uint8_t glyph_down[8] = {     // trend: falling
    0b00100,
    0b00100,
    0b00100,
    0b00100,
    0b10101,        // # # #
    0b01110,        //  ###
    0b00100,        //   #
    0b00000,
};

#define BLINK_PERIOD_MS 1000            // test blink: one toggle per second

static bool backlight_on = false;       // the backlight bit, added to every byte we send
static bool lcd_ready = false;          // true once the HD44780 start-up sequence has worked

static int blink_left = 0;              // test blink: toggles still to do
static absolute_time_t blink_next;      // test blink: when the next toggle is due

// Add (or remove) the backlight bit. Every byte sent to the backpack goes through here,
// so no other code can switch the backlight off by accident.
static uint8_t with_backlight(uint8_t value)
{
    if (backlight_on) {
        return value | PCF_BACKLIGHT;           // "|" sets that bit and leaves the other 7 alone
    }
    return value & (uint8_t)~PCF_BACKLIGHT;     // "& ~bit" clears that bit (~ flips every bit)
}

// Send one byte: the backpack's 8 pins become that byte straight away, and stay that way
// until the next byte.
static int pcf_write(uint8_t value)
{
    uint8_t out = with_backlight(value);
    return i2c_bus_write(LCD_I2C, LCD_ADDR, &out, 1);
}

// Give the LCD 4 bits (a "nibble") on D4..D7.
// The LCD takes the data when EN falls from 1 to 0, so we send the same data twice:
// first with EN = 1, then with EN = 0. Both bytes go in ONE I2C transfer: the PCF8574
// updates its pins after every byte it receives, so this is one EN pulse.
// EN stays high for one byte time on the bus (about 90 us at 100 kHz), far more than
// the 0.45 us the HD44780 needs.
static int write_nibble(uint8_t nibble, uint8_t rs)
{
    uint8_t data = (uint8_t)((nibble & 0x0F) << 4) | rs;  // the nibble goes on bits 4..7
    uint8_t pulse[2] = {
        with_backlight(data | PCF_EN),      // EN = 1: the data is on the pins
        with_backlight(data),               // EN = 0: the falling edge, the LCD reads D4..D7
    };
    return i2c_bus_write(LCD_I2C, LCD_ADDR, pulse, 2);
}

// Send one whole byte as two nibbles: high half first, then low half.
// rs = 0: the byte is a command. rs = PCF_RS: the byte is a character to show.
static int lcd_send(uint8_t byte, uint8_t rs)
{
    int err = write_nibble(byte >> 4, rs);          // e.g. 0x28 >> 4 = 0x2
    if (err == 0) {
        err = write_nibble(byte & 0x0F, rs);        // e.g. 0x28 & 0x0F = 0x8
    }
    // Most commands need 37 us to finish. We can't ask the LCD whether it is done (RW is
    // never used), so we just wait a little longer than that.
    sleep_us(50);
    return err;
}

static int lcd_command(uint8_t cmd)
{
    return lcd_send(cmd, 0);
}

// The HD44780 start-up sequence for 4-bit mode (its datasheet, "initializing by instruction").
// It blocks for about 12 ms, once at boot: short enough for the watchdog (5 s) and WiFi.
static int hd44780_start(void)
{
    // The LCD needs 40 ms after its power comes up. Normally the Pico has been running much
    // longer than that by now; this only waits if lcd_init() is called very early.
    sleep_until(from_us_since_boot(50 * 1000));

    // We don't know what state the LCD is in. After its own power-on it is in 8-bit mode.
    // But it keeps its power when only the Pico restarts (watchdog, update, reset), and then
    // it might be in 4-bit mode, maybe even half-way through a byte. Sending "8-bit mode"
    // (0x3) three times brings it to 8-bit mode from ANY of these states. Then 0x2 switches
    // it to 4-bit mode. In these first 4 steps the LCD still thinks in 8 bits, so each
    // step is a single nibble (D0..D3 aren't wired and read as 0).
    int err = write_nibble(0x3, 0);
    sleep_us(4500);
    if (err == 0) err = write_nibble(0x3, 0);
    sleep_us(4500);
    if (err == 0) err = write_nibble(0x3, 0);
    sleep_us(150);
    if (err == 0) err = write_nibble(0x2, 0);       // now in 4-bit mode: whole bytes from here on
    sleep_us(150);

    if (err == 0) err = lcd_command(LCD_FUNCTION_SET);
    if (err == 0) err = lcd_command(LCD_DISPLAY_OFF);
    if (err == 0) err = lcd_command(LCD_CLEAR);
    sleep_ms(2);                                    // clear is the slow one: 1.52 ms
    if (err == 0) err = lcd_command(LCD_ENTRY_MODE);
    if (err == 0) err = lcd_command(LCD_DISPLAY_ON);
    return err;
}

int lcd_create_char(int slot, const uint8_t pattern[8])
{
    if (!lcd_ready) {
        return PICO_ERROR_GENERIC;
    }
    if (slot < 0 || slot > 7) {
        return PICO_ERROR_INVALID_ARG;      // the HD44780 has room for 8 shapes only
    }
    // Each shape takes 8 bytes of character-shape memory (CGRAM): slot 0 at 0..7,
    // slot 1 at 8..15, ... The cursor moves +1 after each byte, like when writing text.
    int err = lcd_command(LCD_SET_CGRAM | (uint8_t)(slot * 8));
    for (int i = 0; i < 8 && err == 0; i++) {
        err = lcd_send(pattern[i] & 0x1F, PCF_RS);  // RS = 1: data, not a command
    }
    // Important: the cursor is still in CGRAM. Without this, the next "text" would
    // overwrite the shapes instead of appearing on the screen.
    if (err == 0) {
        err = lcd_command(LCD_SET_ADDRESS | 0x00);
    }
    return err;
}

// Load our shapes into slots 0..3 (see LCD_SUB2 etc. in lcd2004.h).
// CGRAM is lost when the LCD loses power, so this is part of every start-up.
static int load_glyphs(void)
{
    int err = lcd_create_char(0, glyph_sub2);
    if (err == 0) err = lcd_create_char(1, glyph_sup3);
    if (err == 0) err = lcd_create_char(2, glyph_up);
    if (err == 0) err = lcd_create_char(3, glyph_down);
    return err;
}

int lcd_init(void)
{
    backlight_on = true;
    lcd_ready = false;
    int err = pcf_write(0);             // all control and data pins low, backlight on
    if (err != 0) {
        printf("[lcd] no answer at 0x%02x: %s\n", LCD_ADDR, i2c_bus_error_text(err));
        return err;
    }
    uint64_t t0 = time_us_64();
    err = hd44780_start();
    if (err != 0) {
        printf("[lcd] start-up failed: %s\n", i2c_bus_error_text(err));
        return err;
    }
    lcd_ready = true;                   // lcd_create_char() needs this
    err = load_glyphs();
    if (err != 0) {
        lcd_ready = false;
        printf("[lcd] loading characters failed: %s\n", i2c_bus_error_text(err));
        return err;
    }
    printf("[lcd] ready at 0x%02x (start-up took %u ms)\n",
           LCD_ADDR, (unsigned)((time_us_64() - t0) / 1000));
    return 0;
}

int lcd_putc(char c)
{
    if (!lcd_ready) {
        return PICO_ERROR_GENERIC;      // no LCD found at start-up
    }
    return lcd_send((uint8_t)c, PCF_RS);
}

int lcd_clear(void)
{
    if (!lcd_ready) {
        return PICO_ERROR_GENERIC;
    }
    int err = lcd_command(LCD_CLEAR);
    sleep_ms(2);                        // 1.52 ms: much slower than other commands
    return err;
}

int lcd_home(void)
{
    if (!lcd_ready) {
        return PICO_ERROR_GENERIC;
    }
    int err = lcd_command(LCD_HOME);
    sleep_ms(2);
    return err;
}

int lcd_set_cursor(int row, int col)
{
    if (!lcd_ready) {
        return PICO_ERROR_GENERIC;
    }
    if (row < 0 || row >= LCD_ROWS || col < 0 || col >= LCD_COLS) {
        return PICO_ERROR_INVALID_ARG;
    }
    // "|" puts the address into the command's lower 7 bits: row 1, col 5 -> 0x80 | 0x45 = 0xC5
    return lcd_command(LCD_SET_ADDRESS | (uint8_t)(row_start[row] + col));
}

int lcd_print(const char *text)
{
    // A C string is characters in a row, ending with a 0 byte ('\0').
    // *text is the character text points at; text++ moves the pointer to the next one.
    while (*text != '\0') {
        int err = lcd_putc(*text);
        if (err != 0) {
            return err;
        }
        text++;
    }
    return 0;
}

int lcd_printf(int row, const char *format, ...)
{
    char line[LCD_COLS + 1];            // 20 characters + the '\0' that ends a C string

    // "..." = any number of extra arguments, like printf. va_list is how a C function gets at
    // them; vsnprintf() is the printf that takes a va_list. It writes at most sizeof(line)
    // bytes, so a long text is cut at 20 characters instead of running past the array.
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);

    // Pad with spaces up to 20: otherwise a shorter text would leave the end of the old one
    // on the screen ("Hello World" then "Hi" would show "Hillo World").
    size_t len = strlen(line);
    while (len < LCD_COLS) {
        line[len] = ' ';
        len++;
    }
    line[LCD_COLS] = '\0';

    int err = lcd_set_cursor(row, 0);
    if (err != 0) {
        return err;
    }
    return lcd_print(line);
}

int lcd_backlight(bool on)
{
    backlight_on = on;
    return pcf_write(0);                // resend the pins with the new backlight bit
}

bool lcd_backlight_is_on(void)
{
    return backlight_on;
}

void lcd_blink(int times)
{
    blink_left = times;
    blink_next = get_absolute_time();   // first toggle on the next lcd_poll()
}

void lcd_poll(void)
{
    // Waiting without blocking: instead of sleep_ms(1000), check "is it time yet?"
    // on every pass of the main loop, and do nothing until it is (like HAL_GetTick() on STM32).
    if (blink_left > 0 && time_reached(blink_next)) {
        int err = lcd_backlight(!backlight_on);
        printf("[lcd] backlight %s%s\n", backlight_on ? "on" : "off", err ? " (no answer)" : "");
        blink_left--;
        blink_next = make_timeout_time_ms(BLINK_PERIOD_MS);
    }
}
