// board_pins.h: every pin, bus, speed and device address of the air quality monitor.
// Change wiring here and nowhere else: no other file writes a pin number or address.
#ifndef BOARD_PINS_H
#define BOARD_PINS_H

#include "hardware/i2c.h"       // i2c0, i2c1
#include "hardware/uart.h"      // uart0, uart1

// --- LCD bus: I2C1 on GP2/GP3 ---
// The LCD's backpack pulls SDA/SCL up to 5 V, so it gets a bus of its own
// (the 3.3 V sensors must never see 5 V).
#define LCD_I2C             i2c1
#define LCD_SDA_PIN         2           // Pico physical pin 4
#define LCD_SCL_PIN         3           // Pico physical pin 5
#define LCD_I2C_HZ          100000      // 100 kHz "standard mode"
#define LCD_ADDR            0x27        // PCF8574 backpack; some use 0x3F (check with "i2c scan")

// --- Sensor bus: GP12/GP13, 3.3 V, software I2C (soft_i2c.c) ---
// Several devices share one bus: each answers only to its own address.
// Done by the CPU, so any two pins would do. i2c0 here only names the bus's slot in
// i2c_bus.c; the I2C0 controller itself stays off.
#define SENSOR_I2C          i2c0
#define SENSOR_SDA_PIN      12          // Pico physical pin 16
#define SENSOR_SCL_PIN      13          // Pico physical pin 17
#define SENSOR_I2C_HZ       50000       // measured: this SCD40 module drops command bytes at 100 kHz
#define SCD40_ADDR          0x62        // CO2 + temperature + humidity
#define ENS160_ADDR         0x53        // air quality index, TVOC, eCO2 (0x52 if ADD is tied to GND)
#define AHT21_ADDR          0x38        // temperature + humidity
#define ENS160_INT_PIN      6           // optional "new data" line, active low (not used yet)

// --- PMS7003 particle sensor (added later): UART0 on GP0/GP1 ---
#define PMS_UART            uart0
#define PMS_TX_PIN          0           // Pico TX -> sensor RX
#define PMS_RX_PIN          1           // sensor TX -> Pico RX
#define PMS_SET_PIN         7           // high = run, low = sleep

// --- UART loopback test port (shell commands uart / baud / loop) ---
#define TEST_UART           uart1
#define TEST_TX_PIN         8           // Pico physical pin 11
#define TEST_RX_PIN         9           // Pico physical pin 12 (jumper 8 -> 9 for the loopback test)
#define TEST_BAUD           115200

#endif
