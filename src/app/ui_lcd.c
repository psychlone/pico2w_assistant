#include <stdio.h>
#include <stdarg.h>             // va_list: functions that take "..." like printf
#include <string.h>             // strlen(), memcpy(), memset()
#include "pico/stdlib.h"

#include "ui_lcd.h"
#include "lcd2004.h"
#include "scd4x.h"
#include "i2c_bus.h"
#include "board_pins.h"

#define UI_VERSION          "v0.1"
#define COUNTER_PERIOD_MS   100         // test counter: 10 updates a second
#define SPLASH_MS           3000        // how long the start-up screen stays
#define READINGS_PERIOD_MS  250         // redraw the readings 4 times a second (RAM only)

// The splash comes first and changes to the readings by itself. One timer serves both:
// during the splash it holds "when the splash ends", afterwards "when to redraw next".
static absolute_time_t screen_next;

// Two copies of the screen, 4 rows x 20 characters each:
//   wanted = what the program wants on the screen (written by ui_printf, fast, RAM only)
//   shown  = what we believe the LCD shows right now (updated by ui_commit after each send)
// These are plain characters, not C strings: no '\0' at the end of a row.
// A 2-D array [4][20] is 4 arrays of 20 chars, one after the other in memory;
// wanted[1][5] is row 1, column 5.
static char wanted[LCD_ROWS][LCD_COLS];
static char shown[LCD_ROWS][LCD_COLS];

static bool counting = false;           // test counter running?
static unsigned long count = 0;         // test counter value
static unsigned long count_chars = 0;   // characters sent while the counter ran
static unsigned count_max_us = 0;       // slowest ui_commit() while the counter ran
static absolute_time_t count_next;      // when the next count is due

void ui_init(void)
{
    // memset(array, value, size) sets every byte of the array to value.
    // sizeof(wanted) = 4 * 20 = 80 bytes: the whole screen at once.
    memset(wanted, ' ', sizeof(wanted));
    // lcd_init() has just blanked the screen, so the LCD shows spaces too:
    // the first ui_commit() only needs to send the characters that aren't spaces.
    memset(shown, ' ', sizeof(shown));
}

void ui_redraw(void)
{
    // '\0' never appears in wanted (ui_printf puts spaces there), so every character now
    // "differs", and the next ui_commit() sends the whole screen.
    memset(shown, '\0', sizeof(shown));
}

void ui_printf(int row, const char *format, ...)
{
    if (row < 0 || row >= LCD_ROWS) {
        return;
    }
    char line[LCD_COLS + 1];            // 20 characters + the '\0' that vsnprintf adds

    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);    // cut at 20 characters
    va_end(args);

    size_t len = strlen(line);
    while (len < LCD_COLS) {            // pad with spaces, so the old text is replaced
        line[len] = ' ';
        len++;
    }
    // Copy the 20 characters (not the '\0') into the shadow row. wanted[row] is the
    // 20-char array of that row; in C an array name used like this means "its first byte".
    memcpy(wanted[row], line, LCD_COLS);
}

int ui_commit(void)
{
    int sent = 0;
    for (int row = 0; row < LCD_ROWS; row++) {
        // After each character the LCD moves its cursor one place right by itself.
        // next_col remembers where that is, so for a run of changed characters
        // (e.g. "41" -> "52") we move the cursor once, not before every character.
        // -1 = "don't know": the first change in each row always moves the cursor.
        int next_col = -1;
        for (int col = 0; col < LCD_COLS; col++) {
            if (shown[row][col] == wanted[row][col]) {
                continue;               // already on the screen: nothing to send
            }
            if (col != next_col) {
                int err = lcd_set_cursor(row, col);
                if (err != 0) {
                    return err;         // LCD not answering: shown[] stays as it was,
                }                       // so this character is tried again next time
            }
            int err = lcd_putc(wanted[row][col]);
            if (err != 0) {
                return err;
            }
            shown[row][col] = wanted[row][col];     // the LCD has it now
            next_col = col + 1;
            sent++;
        }
        // At the end of a row the cursor would carry on in ANOTHER row (row 0 -> row 2,
        // see row_start in lcd2004.c). next_col starts at -1 again for the next row,
        // so the cursor is always set there before writing.
    }
    return sent;
}

void ui_splash(void)
{
    // Which sensors answer on their bus? A probe is a 1-byte read: only a device at that
    // address replies (ACK). The LCD itself is not listed: if you can read this, it works.
    // The SCD40 must be woken before it answers (see scd4x.c): ask its driver instead.
    bool scd40  = scd4x_found();
    bool ens160 = i2c_bus_probe(SENSOR_I2C, ENS160_ADDR);
    bool aht21  = i2c_bus_probe(SENSOR_I2C, AHT21_ADDR);

    // condition ? a : b  is "if condition then a, else b", inside an expression.
    ui_printf(0, "IAQ Monitor " UI_VERSION);
    ui_printf(1, "SCD40  0x%02X %s", SCD40_ADDR,  scd40  ? "found" : "missing");
    ui_printf(2, "ENS160 0x%02X %s", ENS160_ADDR, ens160 ? "found" : "missing");
    ui_printf(3, "AHT21  0x%02X %s", AHT21_ADDR,  aht21  ? "found" : "missing");
    printf("[ui] IAQ Monitor %s: SCD40 %s, ENS160 %s, AHT21 %s\n", UI_VERSION,
           scd40 ? "found" : "missing", ens160 ? "found" : "missing", aht21 ? "found" : "missing");

    screen_next = make_timeout_time_ms(SPLASH_MS);  // ui_poll() changes to the readings then
}

// The readings screen:
//   row 0  "CO2   812 ppm"        (the 2 is the small low "2" made in lcd2004.c)
//   row 3  " 21.4°C   48%RH"
// Rows 1 and 2 stay free for the ENS160 values. "--" until the first reading arrives.
static void show_readings(void)
{
    scd4x_reading_t r;
    // Two string literals side by side, like "CO" LCD_SUB2, are glued into one by the
    // compiler: "CO" "\x08" becomes "CO\x08". Kept as separate pieces, "\xDF" "C" can't be
    // misread as the single hex number \xDFC.
    if (scd4x_latest(&r)) {
        ui_printf(0, "CO" LCD_SUB2 " %5u ppm", r.co2_ppm);
        if (!counting) {                // the test counter uses row 3 too
            // %5.1f: at least 5 characters wide, 1 digit after the point (" 21.4").
            // %3.0f: no digits after the point, so 48.4 is shown as " 48" (rounded).
            ui_printf(3, "%5.1f" LCD_DEGREE "C  %3.0f%%RH", r.temp_c, r.rh_pct);
        }
    } else {
        ui_printf(0, "CO" LCD_SUB2 "    -- ppm");
        if (!counting) {
            ui_printf(3, "  --.-" LCD_DEGREE "C   --%%RH");
        }
    }
    ui_printf(1, "%s", "");             // empty rows: clears what the splash left there
    ui_printf(2, "%s", "");
}

void ui_counter(bool on)
{
    if (on) {
        counting = true;
        count = 0;
        count_chars = 0;
        count_max_us = 0;
        count_next = get_absolute_time();   // first count on the next ui_poll()
        printf("[ui] counter on row 4, %d times a second ('ui count off' stops it)\n",
               1000 / COUNTER_PERIOD_MS);
    } else if (counting) {
        counting = false;
        printf("[ui] counter stopped at %lu: %lu characters sent (%lu.%02lu per update), "
               "slowest commit %u us\n",
               count, count_chars,
               count ? count_chars / count : 0,                 // whole part
               count ? (count_chars * 100 / count) % 100 : 0,   // two decimals
               count_max_us);
    }
}

void ui_poll(void)
{
    // Splash over, or time to redraw the readings? Both just fill the shadow screen;
    // ui_commit() below sends whatever really changed (usually nothing, or a digit or two).
    if (time_reached(screen_next)) {
        show_readings();
        screen_next = make_timeout_time_ms(READINGS_PERIOD_MS);
    }

    if (counting && time_reached(count_next)) {
        count++;
        ui_printf(3, "count %lu", count);
        count_next = make_timeout_time_ms(COUNTER_PERIOD_MS);
    }

    // Called on every pass of the main loop: when nothing changed, this is only 80
    // comparisons in RAM (a few microseconds) and nothing is sent.
    uint64_t t0 = time_us_64();
    int sent = ui_commit();
    unsigned us = (unsigned)(time_us_64() - t0);
    if (counting && sent > 0) {
        count_chars += (unsigned long)sent;
        if (us > count_max_us) {
            count_max_us = us;
        }
    }
}
