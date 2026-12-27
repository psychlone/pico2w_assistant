#include "pico/stdlib.h"
#include "hardware/gpio.h"

#include "soft_i2c.h"

// A device may hold SCL low to say "wait, I'm busy" (clock stretching). Give up after this.
#define STRETCH_MAX_US  1000

// ---------------------------------------------------------------------------------------
// I2C lines are "open drain": anyone may pull a line LOW, nobody drives it HIGH.
// The pull-up resistors on the module make a released line HIGH.
// We do the same with a GPIO pin:
//   pull low = output, with the output value 0 (gpio_init() set it to 0)
//   let go   = input: the pin no longer drives anything, the pull-up wins
// Never driving HIGH is what makes it safe when the sensor pulls the same line low.
// ---------------------------------------------------------------------------------------
static void pull_low(unsigned pin) { gpio_set_dir(pin, GPIO_OUT); }
static void let_go(unsigned pin)   { gpio_set_dir(pin, GPIO_IN); }

// Let SCL go high, and wait until it really is high: a device may still be holding it low.
// Then wait half a clock period, while the device reads (or we read) SDA.
static bool clock_high(const soft_i2c_t *bus)
{
    let_go(bus->scl_pin);
    absolute_time_t give_up = make_timeout_time_us(STRETCH_MAX_US);
    while (!gpio_get(bus->scl_pin)) {
        if (time_reached(give_up)) {
            return false;               // stuck low: no pull-up, or a device hanging on to it
        }
    }
    sleep_us(bus->half_us);
    return true;
}

// START: SDA goes low while SCL is high. This is the only moment (with STOP) when SDA may
// change while SCL is high; every device on the bus sees it and listens for an address.
// Works as a "repeated START" too: SDA is released first, while SCL is still low.
static bool start(const soft_i2c_t *bus)
{
    let_go(bus->sda_pin);
    if (!clock_high(bus)) {
        return false;
    }
    pull_low(bus->sda_pin);
    sleep_us(bus->half_us);
    pull_low(bus->scl_pin);
    return true;
}

// STOP: SDA goes high while SCL is high. The bus is free again.
static void stop(const soft_i2c_t *bus)
{
    pull_low(bus->sda_pin);
    sleep_us(bus->half_us);
    clock_high(bus);
    let_go(bus->sda_pin);
    sleep_us(bus->half_us);
}

// Send 8 bits, highest first, then read the 9th bit: the device's answer.
// ACK = the device pulled SDA low ("got it"), NACK = SDA stayed high ("no").
static int write_byte(const soft_i2c_t *bus, uint8_t byte)
{
    for (int bit = 7; bit >= 0; bit--) {
        // Change SDA only while SCL is low...
        if (byte & (1u << bit)) {
            let_go(bus->sda_pin);       // 1
        } else {
            pull_low(bus->sda_pin);     // 0
        }
        sleep_us(bus->half_us);
        // ...and the device reads it while SCL is high.
        if (!clock_high(bus)) {
            return PICO_ERROR_TIMEOUT;
        }
        pull_low(bus->scl_pin);
    }
    let_go(bus->sda_pin);               // hand SDA to the device for its answer
    sleep_us(bus->half_us);
    if (!clock_high(bus)) {
        return PICO_ERROR_TIMEOUT;
    }
    bool ack = !gpio_get(bus->sda_pin);
    pull_low(bus->scl_pin);
    return ack ? 0 : PICO_ERROR_GENERIC;
}

// Receive 8 bits, then answer: ACK = "send another byte", NACK = "that was the last one".
static int read_byte(const soft_i2c_t *bus, uint8_t *byte, bool ack)
{
    uint8_t value = 0;
    let_go(bus->sda_pin);               // the device drives SDA now
    for (int bit = 7; bit >= 0; bit--) {
        sleep_us(bus->half_us);
        if (!clock_high(bus)) {
            return PICO_ERROR_TIMEOUT;
        }
        if (gpio_get(bus->sda_pin)) {
            value |= (uint8_t)(1u << bit);
        }
        pull_low(bus->scl_pin);
    }
    if (ack) {
        pull_low(bus->sda_pin);         // ACK: SDA low during the 9th clock
    }
    sleep_us(bus->half_us);
    if (!clock_high(bus)) {
        return PICO_ERROR_TIMEOUT;
    }
    pull_low(bus->scl_pin);
    let_go(bus->sda_pin);
    *byte = value;
    return 0;
}

void soft_i2c_init(soft_i2c_t *bus, unsigned sda_pin, unsigned scl_pin, unsigned baud_hz)
{
    bus->sda_pin = sda_pin;
    bus->scl_pin = scl_pin;
    // One clock period = 1 / baud. Half of it, in microseconds: 500000 / baud.
    // The real speed is a little lower: the code between the waits takes time too.
    bus->half_us = 500000u / baud_hz;
    if (bus->half_us == 0) {
        bus->half_us = 1;
    }
    // gpio_init(): plain GPIO (not the I2C controller), input, output value 0.
    gpio_init(sda_pin);
    gpio_init(scl_pin);
    gpio_disable_pulls(sda_pin);        // the module's pull-ups do the job
    gpio_disable_pulls(scl_pin);
}

int soft_i2c_write(const soft_i2c_t *bus, uint8_t addr, const uint8_t *data, size_t len, bool nostop)
{
    if (!start(bus)) {
        return PICO_ERROR_TIMEOUT;
    }
    // The address byte: 7 address bits, then 0 = "I want to write".
    int err = write_byte(bus, (uint8_t)(addr << 1));
    for (size_t i = 0; i < len && err == 0; i++) {
        err = write_byte(bus, data[i]);
    }
    // After an error, always STOP, so the bus is free for the next transfer.
    if (err != 0 || !nostop) {
        stop(bus);
    }
    return err;
}

int soft_i2c_read(const soft_i2c_t *bus, uint8_t addr, uint8_t *data, size_t len, bool nostop)
{
    if (!start(bus)) {
        return PICO_ERROR_TIMEOUT;
    }
    // The address byte with 1 = "I want to read".
    int err = write_byte(bus, (uint8_t)((addr << 1) | 1u));
    for (size_t i = 0; i < len && err == 0; i++) {
        bool more = (i + 1 < len);      // ACK every byte except the last
        err = read_byte(bus, &data[i], more);
    }
    if (err != 0 || !nostop) {
        stop(bus);
    }
    return err;
}
