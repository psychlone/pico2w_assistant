// scd4x.h: the Sensirion SCD40 CO2 sensor (also measures temperature and humidity).
//
// The SCD40 has no registers. Instead, we send it a 16-bit command number, and some commands
// then let us read back "words": 2 data bytes followed by a CRC-8 byte that checks them.
#ifndef SCD4X_H
#define SCD4X_H

#include <stdbool.h>
#include <stdint.h>

// Stop any measurement still running from before a restart (waits 500 ms), then read the
// serial number to prove the sensor talks to us. Returns 0 = OK, negative = error.
int  scd4x_init(void);

// Read the sensor's 48-bit serial number. Returns 0 = OK, negative = error
// (PICO_ERROR_IO = the data arrived damaged: a CRC didn't match).
int  scd4x_read_serial(uint64_t *serial);

// Read the serial number count times and count each kind of result, then write the
// temperature offset back unchanged (tests commands that carry a value + CRC).
// Prints a summary. Blocks about 10 ms per read. Returns 0 = every step passed.
int  scd4x_stress_test(int count);

// true once scd4x_init() has had an answer from the sensor.
bool scd4x_found(void);

#endif
