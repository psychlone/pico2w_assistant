#include "hardware/adc.h"

#include "temperature.h"

#define TEMP_SAMPLES    16          // average several readings: one reading jumps by a few counts
#define ADC_VREF        3.3f        // the ADC compares against the 3.3 V supply
#define ADC_RANGE       4096.0f     // 12-bit ADC: 2^12 steps

void temperature_init(void)
{
    adc_init();
    adc_set_temp_sensor_enabled(true);  // the sensor is off by default to save power
}

uint16_t temperature_read_raw(void)
{
    adc_select_input(ADC_TEMPERATURE_CHANNEL_NUM);  // the last ADC input is the sensor
    uint32_t sum = 0;
    for (int i = 0; i < TEMP_SAMPLES; i++) {
        sum += adc_read();          // one conversion takes about 2 us
    }
    return (uint16_t)(sum / TEMP_SAMPLES);
}

float temperature_raw_to_c(uint16_t raw)
{
    float volts = raw * ADC_VREF / ADC_RANGE;
    // From the RP2350 datasheet: 0.706 V at 27 C, falling 1.721 mV per degree.
    return 27.0f - (volts - 0.706f) / 0.001721f;
}

float temperature_read_c(void)
{
    return temperature_raw_to_c(temperature_read_raw());
}
