// ui_lcd.h: what the LCD shows, kept in a "shadow" copy of the screen in RAM.
//
// Code that wants to show something writes into the shadow copy (ui_printf), which is fast and
// never touches I2C. ui_commit() then compares the shadow copy with what the LCD shows right
// now and sends only the characters that are different. A number going from 41 to 42 costs
// one character on the bus instead of a whole row, and nothing else on the screen is rewritten,
// so nothing flickers.
#ifndef UI_LCD_H
#define UI_LCD_H

#include <stdbool.h>

// Fill the shadow copy with spaces and mark the whole screen as "to be sent".
void ui_init(void);

// Put one whole row (0..3) into the shadow copy, printf-style. Cut or padded to 20 characters.
// Nothing reaches the LCD until ui_commit().
void ui_printf(int row, const char *format, ...);

// Send every character that differs from what the LCD shows. Returns how many were sent,
// or a negative error (the LCD didn't answer; the rest is tried again next time).
int  ui_commit(void);

// Forget what the LCD shows, so the next ui_commit() sends everything again.
// Use it after something wrote to the LCD directly (lcd_init, lcd_print, lcd_clear...).
void ui_redraw(void);

// Start-up screen: name, version, and which sensors answered on the I2C bus.
// After 3 s ui_poll() changes to the readings screen (CO2 on row 0, temperature and
// humidity on row 3, "--" until the first reading).
void ui_splash(void);

// Test: a counter on row 3, counted up 10 times a second, until switched off.
void ui_counter(bool on);

// Call every pass of the main loop. Never blocks for long (about 1 ms per changed character).
void ui_poll(void);

#endif
