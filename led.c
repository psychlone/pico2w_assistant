#include "pico/cyw43_arch.h"    // the LED lives on the CYW43 WiFi chip

#include "led.h"

static bool led_on = false;     // the chip can't tell us, so we remember what we wrote

void led_set(bool on)
{
    led_on = on;
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
}

bool led_get(void)
{
    return led_on;
}
