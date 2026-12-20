// lcd2004.h: the 20 x 4 character LCD, driven through its PCF8574 I2C "backpack".
//
// The LCD itself (an HD44780 controller) needs 8+ wires. The backpack is an I2C chip with
// 8 output pins soldered to those wires: we send it one byte, and its 8 pins copy that byte.
#ifndef LCD2004_H
#define LCD2004_H

#include <stdbool.h>
#include <stdint.h>

#define LCD_ROWS    4                   // rows are numbered 0..3 (top to bottom)
#define LCD_COLS    20                  // columns are numbered 0..19 (left to right)

// Special characters, as strings, to put inside text:
//     lcd_printf(0, "CO" LCD_SUB2 " %d ppm", co2);
// C glues string literals that stand next to each other into one: "CO" "\x08" " %d ppm".
//
// Our own shapes, loaded by lcd_init() into slots 0..3. Codes 8..15 show the same 8 slots as
// codes 0..7; we use 8..11 because code 0 is '\0', which ends a C string.
#define LCD_SUB2    "\x08"              // small low 2   (CO2)
#define LCD_SUP3    "\x09"              // small high 3  (m3)
#define LCD_UP      "\x0A"              // arrow up      (rising)
#define LCD_DOWN    "\x0B"              // arrow down    (falling)
// Already in the LCD's built-in character table (its "A00" ROM):
#define LCD_DEGREE  "\xDF"              // degree sign
#define LCD_MICRO   "\xE4"              // micro sign (ug/m3)

// Check that the backpack answers, switch the backlight on, and run the LCD's start-up
// sequence (blank screen, no cursor). Blocks for about 12 ms. Can be called again at any time.
// Returns 0 = OK, negative = error (the LCD is not connected, see i2c_bus_error_text()).
int  lcd_init(void);

// Show one character at the cursor; the cursor then moves one place right.
// Returns 0 = OK, negative = error (also when lcd_init() didn't succeed).
int  lcd_putc(char c);

// Blank the whole screen, cursor to row 0, column 0. Takes 2 ms.
int  lcd_clear(void);

// Cursor to row 0, column 0 without changing the text. Takes 2 ms.
int  lcd_home(void);

// Move the cursor: row 0..3, col 0..19. The next character appears there.
int  lcd_set_cursor(int row, int col);

// Show a text from the cursor on. It is not cut or padded: past column 19 it carries on
// in another row (row 0 -> row 2, row 1 -> row 3), so prefer lcd_printf() for whole rows.
int  lcd_print(const char *text);

// Fill one whole row (0..3), printf-style: lcd_printf(1, "CO2 %d ppm", co2).
// The text is cut at 20 characters, or padded with spaces to 20, so the old text is gone.
// Takes about 13 ms.
int  lcd_printf(int row, const char *format, ...);

// Define one of the 8 custom character shapes (slot 0..7): pattern = 8 rows, low 5 bits each.
// Show it with character code 8 + slot. Moves the cursor to row 0, column 0.
int  lcd_create_char(int slot, const uint8_t pattern[8]);

// Backlight on or off. Returns 0 = OK, negative = error.
int  lcd_backlight(bool on);
bool lcd_backlight_is_on(void);

// Test: toggle the backlight once a second, `times` times. lcd_poll() does the waiting.
void lcd_blink(int times);

// Call every pass of the main loop. Never blocks.
void lcd_poll(void);

#endif
