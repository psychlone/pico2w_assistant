#ifndef I2C_BUS_H
#define I2C_BUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hardware/i2c.h"

// Small helpers around the SDK's I2C functions, used by every sensor driver.
// Every call has a timeout, so a missing or stuck device can never freeze the program.
// Return value of the read/write helpers: 0 = OK, negative = error:
//   PICO_ERROR_GENERIC (-1)  the device did not answer (no ACK: wrong address, not connected)
//   PICO_ERROR_TIMEOUT (-2)  the bus did not move (e.g. a line held low); the bus is reset after this

// Set up one I2C controller on two pins. Returns the real bus speed in Hz.
unsigned i2c_bus_init(i2c_inst_t *i2c, unsigned sda_pin, unsigned scl_pin, unsigned baud_hz);

// The same bus, but done in software on plain GPIO pins (see soft_i2c.h). Every function
// below then uses software I2C for this bus; the controller named by i2c stays off.
unsigned i2c_bus_init_soft(i2c_inst_t *i2c, unsigned sda_pin, unsigned scl_pin, unsigned baud_hz);

// Ask every address 0x08..0x77 "are you there?" and print who answered. Returns how many.
int i2c_bus_scan(i2c_inst_t *i2c);

// Is there a device at this address? (a 1-byte read that only that device answers)
bool i2c_bus_probe(i2c_inst_t *i2c, uint8_t addr);

// Raw transfers: send len bytes / receive len bytes.
int i2c_bus_write(i2c_inst_t *i2c, uint8_t addr, const uint8_t *data, size_t len);
int i2c_bus_read(i2c_inst_t *i2c, uint8_t addr, uint8_t *data, size_t len);

// Register access (devices with numbered registers, e.g. the ENS160):
// write: [reg][data...]   read: [reg], then read len bytes back.
int i2c_bus_write_reg(i2c_inst_t *i2c, uint8_t addr, uint8_t reg, const uint8_t *data, size_t len);
int i2c_bus_read_reg(i2c_inst_t *i2c, uint8_t addr, uint8_t reg, uint8_t *data, size_t len);

// Text for an error code, for log messages.
const char *i2c_bus_error_text(int err);

#endif
