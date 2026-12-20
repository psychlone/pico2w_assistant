#include <stdio.h>
#include "crc8.h"

uint8_t crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0xFF;                         // start value
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];                         // mix the next byte in
        for (int bit = 0; bit < 8; bit++) {
            // Top bit set: shift and "subtract" (XOR) the polynomial; otherwise just shift.
            // (crc << 1) is computed as an int; storing it in a uint8_t keeps the low 8 bits.
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

bool crc8_self_test(void)
{
    const uint8_t example[] = { 0xBE, 0xEF };   // from the Sensirion datasheet
    uint8_t crc = crc8(example, sizeof example);
    bool ok = (crc == 0x92);
    printf("[crc8] self-test: %s (0xBEEF -> 0x%02X, expected 0x92)\n", ok ? "CRC OK" : "CRC FAILED", crc);
    return ok;
}
