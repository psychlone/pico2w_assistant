#ifndef CRC8_H
#define CRC8_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// CRC-8 as used by Sensirion (SCD40) and the AHT21: polynomial 0x31, start value 0xFF,
// no final XOR. The sensors send one of these after every 2 data bytes.
uint8_t crc8(const uint8_t *data, size_t len);

// Check crc8() against the example in the Sensirion datasheet. Prints the result.
bool crc8_self_test(void);

#endif
