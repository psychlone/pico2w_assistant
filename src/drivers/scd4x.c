#include <stdio.h>
#include "pico/stdlib.h"

#include "scd4x.h"
#include "i2c_bus.h"
#include "crc8.h"
#include "board_pins.h"

// Command numbers, from the SCD4x datasheet. Each is 16 bits, sent high byte first.
#define CMD_STOP_PERIODIC       0x3F86  // stop measuring; the sensor then needs 500 ms
#define CMD_GET_SERIAL          0x3682  // answer: 3 words; ready after 1 ms
#define CMD_GET_TEMP_OFFSET     0x2318  // answer: 1 word; ready after 1 ms
#define CMD_SET_TEMP_OFFSET     0x241D  // + 1 argument word; done after 1 ms (kept in RAM only)

#define STOP_WAIT_MS            500
#define SERIAL_WAIT_MS          1
#define OFFSET_WAIT_MS          1
#define SLEEP_GAP_MS            60      // longer than the ~50 ms after which the sensor sleeps
#define WAKE_TRIES              10      // measured: it answers from about the 4th try
#define WAKE_SETTLE_MS          2       // measured: a command 1 ms after waking works, 0.5 ms doesn't

static bool found = false;

// This module's sensor falls asleep when the bus has been quiet for more than about 20-50 ms.
// Asleep, it doesn't answer at all, and the first few transfers only wake it up. Measured:
//   - it answers its address from about the 4th try (each try is about 0.1 ms)
//   - it then needs about 1 ms more before it accepts a command
//   - it stays awake for at least 20 ms after the last transfer
// So before each command: knock on its address until it answers, then wait 2 ms.
// (The datasheet of a genuine SCD40 describes none of this.)
static int wake(void)
{
    for (int i = 0; i < WAKE_TRIES; i++) {
        if (i2c_bus_probe(SENSOR_I2C, SCD40_ADDR)) {
            sleep_ms(WAKE_SETTLE_MS);
            return 0;
        }
    }
    return PICO_ERROR_GENERIC;          // never answered: not connected
}

// Send one 16-bit command. The bus is byte-wide, so it goes as 2 bytes, high byte first
// ("big-endian"): 0x3682 -> 0x36, then 0x82.
static int send_command(uint16_t cmd)
{
    int err = wake();
    if (err != 0) {
        return err;
    }
    uint8_t bytes[2] = {
        (uint8_t)(cmd >> 8),            // high byte: shift the top 8 bits down
        (uint8_t)(cmd & 0xFF),          // low byte: keep only the bottom 8 bits
    };
    return i2c_bus_write(SENSOR_I2C, SCD40_ADDR, bytes, 2);
}

// Send a command that carries one 16-bit value (an "argument"). The value travels like an
// answer word, just in the other direction: high byte, low byte, then the CRC of those two.
// The sensor checks that CRC and ignores the command if it doesn't match.
//   bytes on the bus: [cmd high][cmd low][arg high][arg low][CRC of arg]
static int send_command_arg(uint16_t cmd, uint16_t arg)
{
    int err = wake();
    if (err != 0) {
        return err;
    }
    uint8_t bytes[5] = {
        (uint8_t)(cmd >> 8),
        (uint8_t)(cmd & 0xFF),
        (uint8_t)(arg >> 8),
        (uint8_t)(arg & 0xFF),
        0,                              // the CRC, filled in on the next line
    };
    bytes[4] = crc8(&bytes[2], 2);      // CRC of the 2 argument bytes only, not the command
    return i2c_bus_write(SENSOR_I2C, SCD40_ADDR, bytes, 5);
}

// Read n words. On the bus each word is 3 bytes: [high byte][low byte][CRC of those two].
// The CRC is checked for every word; one mismatch and the whole answer is rejected.
// Call it within a few ms of send_command(): the sensor is still awake then.
static int read_words(uint16_t *words, int n)
{
    uint8_t buf[3 * 9];                 // room for up to 9 words (the longest SCD40 answer)
    if (n < 1 || n > 9) {
        return PICO_ERROR_INVALID_ARG;
    }
    int err = i2c_bus_read(SENSOR_I2C, SCD40_ADDR, buf, (size_t)(3 * n));
    if (err != 0) {
        return err;
    }
    for (int i = 0; i < n; i++) {
        uint8_t *w = &buf[3 * i];       // w points at this word's 3 bytes
        if (crc8(w, 2) != w[2]) {
            printf("[scd40] CRC error in word %d: got 0x%02x, expected 0x%02x\n",
                   i, w[2], crc8(w, 2));
            return PICO_ERROR_IO;
        }
        words[i] = (uint16_t)((w[0] << 8) | w[1]);  // glue the 2 bytes back together
    }
    return 0;
}

int scd4x_read_serial(uint64_t *serial)
{
    int err = send_command(CMD_GET_SERIAL);
    if (err != 0) {
        return err;
    }
    sleep_ms(SERIAL_WAIT_MS);           // the sensor needs 1 ms to prepare the answer

    uint16_t w[3];
    err = read_words(w, 3);
    if (err != 0) {
        return err;
    }
    // 3 words x 16 bits = a 48-bit number. uint64_t (64 bits) is the smallest C type that
    // holds it. The cast to uint64_t comes first: shifting a 16-bit value left by 32 would
    // otherwise lose the bits.
    *serial = ((uint64_t)w[0] << 32) | ((uint64_t)w[1] << 16) | w[2];
    return 0;
}

// The raw temperature offset word, exactly as the sensor stores it (no unit conversion yet).
static int get_offset_word(uint16_t *word)
{
    int err = send_command(CMD_GET_TEMP_OFFSET);
    if (err != 0) {
        return err;
    }
    sleep_ms(OFFSET_WAIT_MS);
    return read_words(word, 1);
}

int scd4x_stress_test(int count)
{
    // One tally per kind of result. The array index is the kind:
    // 0 = ok, 1 = no answer, 2 = timeout, 3 = CRC error, 4 = other error, 5 = wrong number.
    int tally[6] = {0};
    uint64_t first = 0;
    bool have_first = false;

    for (int i = 0; i < count; i++) {
        // Every 10th read starts after a pause long enough for the sensor to fall asleep,
        // so the wake-up path is tested too, not only back-to-back reads.
        if (i % 10 == 9) {
            sleep_ms(SLEEP_GAP_MS);
        }
        uint64_t serial;
        int err = scd4x_read_serial(&serial);
        if (err == 0) {
            if (!have_first) {
                first = serial;         // every later read must give this same number
                have_first = true;
            }
            tally[serial == first ? 0 : 5]++;
        } else if (err == PICO_ERROR_GENERIC) {
            tally[1]++;
        } else if (err == PICO_ERROR_TIMEOUT) {
            tally[2]++;
        } else if (err == PICO_ERROR_IO) {
            tally[3]++;
        } else {
            tally[4]++;
        }
    }
    printf("[scd40] %d serial reads: %d ok, %d no answer, %d timeout, %d CRC error, "
           "%d other error, %d different number\n",
           count, tally[0], tally[1], tally[2], tally[3], tally[4], tally[5]);

    // The argument path: read the temperature offset, write the same value back, read it
    // again. Nothing changes, but the write only works if its CRC byte was right.
    uint16_t before = 0, after = 0;
    int err = get_offset_word(&before);
    if (err == 0) {
        err = send_command_arg(CMD_SET_TEMP_OFFSET, before);
    }
    if (err == 0) {
        sleep_ms(OFFSET_WAIT_MS);
        err = get_offset_word(&after);
    }
    if (err != 0) {
        printf("[scd40] offset write-back failed: %s\n", i2c_bus_error_text(err));
    } else {
        printf("[scd40] offset write-back: read 0x%04x, wrote 0x%04x, read 0x%04x -> %s\n",
               before, before, after, before == after ? "same" : "CHANGED");
    }

    bool pass = (tally[0] == count) && err == 0 && before == after;
    printf("[scd40] stress test %s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : PICO_ERROR_GENERIC;
}

int scd4x_init(void)
{
    found = false;
    // After a Pico-only restart the sensor may still be measuring (it keeps its power).
    // While it measures it ignores most commands, so stop it first. Harmless if it was idle.
    int err = send_command(CMD_STOP_PERIODIC);
    if (err != 0) {
        printf("[scd40] no answer at 0x%02x: %s\n", SCD40_ADDR, i2c_bus_error_text(err));
        return err;
    }
    // Once at boot, so a plain sleep is acceptable here (the watchdog allows 5 s).
    sleep_ms(STOP_WAIT_MS);

    uint64_t serial;
    err = scd4x_read_serial(&serial);
    if (err != 0) {
        printf("[scd40] reading the serial number failed: %s\n", i2c_bus_error_text(err));
        return err;
    }
    found = true;
    // %012llx: 64-bit ("ll") hex, at least 12 digits, padded with 0. The cast makes sure
    // the value really is an "unsigned long long", the type %llx expects.
    printf("[scd40] found at 0x%02x, serial number 0x%012llx (3 CRCs ok)\n",
           SCD40_ADDR, (unsigned long long)serial);
    return 0;
}

bool scd4x_found(void)
{
    return found;
}
