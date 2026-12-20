#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"

#include "i2c_bus.h"
#include "board_pins.h"

// One byte at 100 kHz takes 9 clock pulses = 90 us. Allow 1 ms plus 0.5 ms per byte:
// plenty for a working device, short enough that a dead bus costs little time.
#define TIMEOUT_US(len)     (1000u + 500u * (unsigned)(len))

#define REG_WRITE_MAX       32          // longest register write we support (bytes after the register)

// Each controller's pins and speed, kept so the bus can be reset after a timeout.
typedef struct {
    unsigned sda_pin;
    unsigned scl_pin;
    unsigned baud_hz;                   // 0 = not set up yet
} bus_info_t;

static bus_info_t buses[2];             // [0] = i2c0, [1] = i2c1

static bus_info_t *info(i2c_inst_t *i2c)
{
    return &buses[i2c_get_index(i2c)];  // i2c0 -> 0, i2c1 -> 1
}

unsigned i2c_bus_init(i2c_inst_t *i2c, unsigned sda_pin, unsigned scl_pin, unsigned baud_hz)
{
    unsigned real_hz = i2c_init(i2c, baud_hz);      // controller on, speed set
    gpio_set_function(sda_pin, GPIO_FUNC_I2C);      // hand the pins to the I2C controller
    gpio_set_function(scl_pin, GPIO_FUNC_I2C);
    // No internal pull resistors: every module brings its own pull-ups (the LCD's go to 5 V,
    // and an internal one to 3.3 V would only fight them).
    gpio_disable_pulls(sda_pin);
    gpio_disable_pulls(scl_pin);

    bus_info_t *b = info(i2c);
    b->sda_pin = sda_pin;
    b->scl_pin = scl_pin;
    b->baud_hz = baud_hz;
    printf("[i2c] i2c%u on GP%u (SDA) / GP%u (SCL) at %u kHz\n",
           i2c_get_index(i2c), sda_pin, scl_pin, real_hz / 1000);
    return real_hz;
}

// After a timeout the controller can be stuck half-way through a transfer: start it again.
static void reset_bus(i2c_inst_t *i2c)
{
    i2c_deinit(i2c);
    i2c_init(i2c, info(i2c)->baud_hz);
}

// The SDK returns "bytes moved" or a negative error. Turn that into 0 = OK / negative = error.
static int result(i2c_inst_t *i2c, int rc, size_t len)
{
    if (rc == (int)len) {
        return 0;
    }
    if (rc == PICO_ERROR_TIMEOUT) {
        reset_bus(i2c);
    }
    return rc < 0 ? rc : PICO_ERROR_GENERIC;    // fewer bytes than asked: treat as "no answer"
}

int i2c_bus_write(i2c_inst_t *i2c, uint8_t addr, const uint8_t *data, size_t len)
{
    int rc = i2c_write_timeout_us(i2c, addr, data, len, false, TIMEOUT_US(len));
    return result(i2c, rc, len);
}

int i2c_bus_read(i2c_inst_t *i2c, uint8_t addr, uint8_t *data, size_t len)
{
    int rc = i2c_read_timeout_us(i2c, addr, data, len, false, TIMEOUT_US(len));
    return result(i2c, rc, len);
}

bool i2c_bus_probe(i2c_inst_t *i2c, uint8_t addr)
{
    uint8_t dummy;                      // the byte itself doesn't matter, only the ACK
    return i2c_bus_read(i2c, addr, &dummy, 1) == 0;
}

int i2c_bus_write_reg(i2c_inst_t *i2c, uint8_t addr, uint8_t reg, const uint8_t *data, size_t len)
{
    if (len > REG_WRITE_MAX) {
        return PICO_ERROR_INVALID_ARG;
    }
    uint8_t buf[1 + REG_WRITE_MAX];     // register number first, then the data, in one transfer
    buf[0] = reg;
    for (size_t i = 0; i < len; i++) {
        buf[1 + i] = data[i];
    }
    return i2c_bus_write(i2c, addr, buf, 1 + len);
}

int i2c_bus_read_reg(i2c_inst_t *i2c, uint8_t addr, uint8_t reg, uint8_t *data, size_t len)
{
    // nostop = true: no STOP after the register number, so the read follows with a
    // "repeated START" and no other bus user can get in between.
    int rc = i2c_write_timeout_us(i2c, addr, &reg, 1, true, TIMEOUT_US(1));
    int err = result(i2c, rc, 1);
    if (err != 0) {
        return err;
    }
    return i2c_bus_read(i2c, addr, data, len);
}

const char *i2c_bus_error_text(int err)
{
    switch (err) {
    case 0:                     return "ok";
    case PICO_ERROR_GENERIC:    return "no answer (not connected, or wrong address)";
    case PICO_ERROR_TIMEOUT:    return "timeout (bus stuck)";
    case PICO_ERROR_INVALID_ARG:return "bad argument";
    default:                    return "error";
    }
}

// What we expect at each address, so the scan can name what it finds.
static const char *device_name(i2c_inst_t *i2c, uint8_t addr)
{
    if (i2c == LCD_I2C && (addr == 0x27 || addr == 0x3F)) {
        return "LCD backpack (PCF8574)";
    }
    if (i2c == SENSOR_I2C) {
        switch (addr) {
        case SCD40_ADDR:  return "SCD40 (CO2)";
        case ENS160_ADDR: return "ENS160 (air quality)";
        case AHT21_ADDR:  return "AHT21 (temperature, humidity)";
        }
    }
    return "unknown device";
}

int i2c_bus_scan(i2c_inst_t *i2c)
{
    bus_info_t *b = info(i2c);
    unsigned index = i2c_get_index(i2c);
    if (b->baud_hz == 0) {
        printf("i2c%u: not set up\n", index);
        return 0;
    }
    printf("i2c%u (GP%u SDA, GP%u SCL): ", index, b->sda_pin, b->scl_pin);

    // An idle I2C bus is HIGH: the pull-up resistors hold both lines up.
    // A line reading LOW means a device is holding it down (a "stuck" bus).
    bool sda_high = gpio_get(b->sda_pin);
    bool scl_high = gpio_get(b->scl_pin);
    if (!sda_high || !scl_high) {
        printf("%s%s%s held low: a device is stuck, or the wiring is wrong\n",
               sda_high ? "" : "SDA", (!sda_high && !scl_high) ? " and " : "", scl_high ? "" : "SCL");
        return 0;
    }

    // 0x00..0x07 and 0x78..0x7F are reserved by the I2C standard: real devices use 0x08..0x77.
    // On a working bus, an empty address is answered at once with "no ACK".
    // A TIMEOUT instead means the bus itself doesn't work: usually no pull-up resistors,
    // i.e. nothing connected. Then there's no point asking all 112 addresses.
    int found = 0;
    int timeouts = 0;
    uint64_t t0 = time_us_64();
    for (unsigned addr = 0x08; addr <= 0x77; addr++) {
        uint8_t dummy;
        int err = i2c_bus_read(i2c, (uint8_t)addr, &dummy, 1);
        if (err == 0) {                                             // ACK = someone is there
            printf("\n  0x%02x  %s", addr, device_name(i2c, (uint8_t)addr));
            found++;
        } else if (err == PICO_ERROR_TIMEOUT && ++timeouts >= 3 && found == 0) {
            printf("no devices: bus not responding (nothing connected, or no pull-up resistors)\n");
            return 0;
        }
    }
    unsigned ms = (unsigned)((time_us_64() - t0) / 1000);
    if (found == 0) {
        printf("no devices (%u ms)\n", ms);
    } else {
        printf("\n  %d device(s) (%u ms)\n", found, ms);
    }
    return found;
}
