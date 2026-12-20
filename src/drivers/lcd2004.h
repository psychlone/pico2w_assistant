// lcd2004.h: the 20 x 4 character LCD, driven through its PCF8574 I2C "backpack".
//
// The LCD itself (an HD44780 controller) needs 8+ wires. The backpack is an I2C chip with
// 8 output pins soldered to those wires: we send it one byte, and its 8 pins copy that byte.
#ifndef LCD2004_H
#define LCD2004_H

#include <stdbool.h>

// Check that the backpack answers and switch the backlight on.
// Returns 0 = OK, negative = error (the LCD is not connected, see i2c_bus_error_text()).
int  lcd_init(void);

// Backlight on or off. Returns 0 = OK, negative = error.
int  lcd_backlight(bool on);
bool lcd_backlight_is_on(void);

// Test: toggle the backlight once a second, `times` times. lcd_poll() does the waiting.
void lcd_blink(int times);

// Call every pass of the main loop. Never blocks.
void lcd_poll(void);

#endif
