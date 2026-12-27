// soft_i2c.h: I2C done by the CPU itself ("bit-banging"): two plain GPIO pins, switched
// between "pull low" and "let go" in the right order, instead of the I2C controller.
//
// Used for the sensor bus: the SCD40 module has to be woken with transfers that carry only
// an address and no data, and the RP2350's I2C controller can't send those. Software I2C
// can. Slower and uses the CPU (about 2 ms for a 9-byte read at 50 kHz), but every step
// is visible in the code.
#ifndef SOFT_I2C_H
#define SOFT_I2C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// One software bus: its two pins and its speed.
typedef struct {
    unsigned sda_pin;
    unsigned scl_pin;
    unsigned half_us;           // half a clock period in microseconds (5 us -> about 100 kHz)
} soft_i2c_t;

// Set the pins up (plain GPIO, released = high through the pull-up resistors).
void soft_i2c_init(soft_i2c_t *bus, unsigned sda_pin, unsigned scl_pin, unsigned baud_hz);

// Same meaning as the SDK's i2c_write/read: send / receive len bytes.
// nostop = true: no STOP at the end, so the next transfer starts with a "repeated START".
// len may be 0 for a write: only the address is sent (an "are you there?" check).
// Returns 0 = OK, PICO_ERROR_GENERIC = no ACK, PICO_ERROR_TIMEOUT = SCL held low too long.
int soft_i2c_write(const soft_i2c_t *bus, uint8_t addr, const uint8_t *data, size_t len, bool nostop);
int soft_i2c_read(const soft_i2c_t *bus, uint8_t addr, uint8_t *data, size_t len, bool nostop);

#endif
