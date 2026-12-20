#ifndef LED_H
#define LED_H

#include <stdbool.h>

// The on-board LED (wired to the CYW43 WiFi chip, not to an RP2350 pin).
// Call after cyw43_arch_init() (done inside wifi_init()).
void led_set(bool on);
bool led_get(void);

#endif
