#ifndef TEMPERATURE_H
#define TEMPERATURE_H

#include <stdint.h>

// The RP2350's built-in temperature sensor, read through the ADC.
// It measures the chip itself (which runs a few degrees above the room).
void     temperature_init(void);
uint16_t temperature_read_raw(void);    // ADC counts, 0..4095, averaged
float    temperature_raw_to_c(uint16_t raw);
float    temperature_read_c(void);      // read + convert, degrees Celsius

#endif
