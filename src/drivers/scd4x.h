// scd4x.h: the Sensirion SCD40 CO2 sensor (also measures temperature and humidity).
//
// The SCD40 has no registers. Instead, we send it a 16-bit command number, and some commands
// then let us read back "words": 2 data bytes followed by a CRC-8 byte that checks them.
//
// The driver never waits long: scd4x_poll(), called on every pass of the main loop, does the
// next step when its time has come (500 ms after "stop", a "new reading?" check every second).
#ifndef SCD4X_H
#define SCD4X_H

#include <stdbool.h>
#include <stdint.h>

// One reading, already in real units.
typedef struct {
    uint16_t co2_ppm;       // CO2 in parts per million (outdoor air is about 420)
    float    temp_c;        // temperature in degrees C
    float    rh_pct;        // relative humidity in %
} scd4x_reading_t;

// The sensor's settings, in real units.
typedef struct {
    float    temp_offset_c; // subtracted from the measured temperature (the sensor warms itself)
    unsigned altitude_m;    // height above sea level: thinner air reads as less CO2
    bool     asc_on;        // automatic self-calibration (assumes fresh air now and then)
} scd4x_settings_t;

// Send "stop" (in case it is still measuring from before a restart) and return straight away.
// 500 ms later scd4x_poll() reads the serial number and starts measuring.
// Returns 0 = the sensor answered, negative = error (scd4x_poll() then keeps trying).
int  scd4x_init(void);

// Call on every pass of the main loop. Returns quickly when there is nothing to do.
// Also recovers by itself: after 3 failed checks in a row, or 15 s without a new reading,
// the sensor is stopped and started again; if it doesn't answer, it is tried every 2 s.
void scd4x_poll(void);

// Start / stop measuring. Settings, the serial number and the stress test only work while
// stopped: during measuring the sensor accepts just "data ready", "read" and "stop".
int  scd4x_start(void);
int  scd4x_stop(void);

// Copy the newest reading into *reading. Returns false if there is none yet, or if it is
// more than 15 s old (the sensor stopped delivering).
bool scd4x_latest(scd4x_reading_t *reading);

// Settings: only while stopped (PICO_ERROR_NOT_PERMITTED otherwise). 0 = OK, negative = error.
// "set" changes the sensor's RAM only: lost at power-off unless saved.
int  scd4x_get_settings(scd4x_settings_t *settings);
int  scd4x_set_temp_offset(float offset_c);     // 0 .. 20 degrees C (default 4)
int  scd4x_set_altitude(unsigned metres);       // 0 .. 3000 m (default 0)

// Copy the current settings into the sensor's EEPROM (blocks 800 ms). The EEPROM wears out
// after about 2000 writes: call this only on request, never automatically.
int  scd4x_save_settings(void);

// Load the saved settings from the EEPROM, as at power-up (throws away unsaved changes).
int  scd4x_reload_settings(void);

// Print each new reading on the serial console (on at boot).
void scd4x_print_readings(bool on);

// Read the sensor's 48-bit serial number (only while stopped). Returns 0 = OK, negative =
// error (PICO_ERROR_IO = a CRC didn't match, PICO_ERROR_NOT_PERMITTED = measuring).
int  scd4x_read_serial(uint64_t *serial);

// Read the serial number count times and count each kind of result, then write the
// temperature offset back unchanged (tests commands that carry a value + CRC).
// Only while stopped. Prints a summary. Blocks about 10 ms per read. Returns 0 = all passed.
int  scd4x_stress_test(int count);

// true once the sensor has answered (and false again if it stops answering).
bool scd4x_found(void);

#endif
