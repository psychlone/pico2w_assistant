#include <stdio.h>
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

#define BLINK_PERIOD_MS 1000            // test blink: one toggle per second

static bool backlight_on = false;       // the backlight bit, added to every byte we send

static int blink_left = 0;              // test blink: toggles still to do
static absolute_time_t blink_next;      // test blink: when the next toggle is due

// Send one byte: the backpack's 8 pins become that byte straight away, and stay that way
// until the next byte. The backlight bit is added here, in one place, so no other code
// can switch the backlight off by accident (every byte we send carries it along).
static int pcf_write(uint8_t value)
{
    if (backlight_on) {
        value |= PCF_BACKLIGHT;         // "|=" sets that bit and leaves the other 7 alone
    } else {
        value &= (uint8_t)~PCF_BACKLIGHT;   // "&= ~bit" clears that bit (~ flips every bit)
    }
    return i2c_bus_write(LCD_I2C, LCD_ADDR, &value, 1);
}

int lcd_init(void)
{
    backlight_on = true;
    int err = pcf_write(0);             // all control and data pins low, backlight on
    if (err == 0) {
        printf("[lcd] backpack found at 0x%02x\n", LCD_ADDR);
    } else {
        printf("[lcd] no answer at 0x%02x: %s\n", LCD_ADDR, i2c_bus_error_text(err));
    }
    return err;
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
