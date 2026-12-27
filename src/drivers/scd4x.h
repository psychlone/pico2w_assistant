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

// Send "stop" (in case it is still measuring from before a restart) and return straight away.
// 500 ms later scd4x_poll() reads the serial number and starts measuring.
// Returns 0 = the sensor answered, negative = error.
int  scd4x_init(void);

// Call on every pass of the main loop. Returns quickly when there is nothing to do.
void scd4x_poll(void);

// Start / stop measuring. Settings, the serial number and the stress test only work while
// stopped: during measuring the sensor accepts just "data ready", "read" and "stop".
int  scd4x_start(void);
int  scd4x_stop(void);

// Copy the newest reading into *reading. Returns false if there is none yet.
bool scd4x_latest(scd4x_reading_t *reading);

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
