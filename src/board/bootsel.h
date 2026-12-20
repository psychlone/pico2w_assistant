#ifndef BOOTSEL_H
#define BOOTSEL_H

#include <stdbool.h>

// The BOOTSEL button, read as a normal button while the program runs.
// (Held at power-up it still starts the USB bootloader, as always.)
// Each call stops the flash for a few microseconds, so don't call it in a tight loop.
bool bootsel_pressed(void);

#endif
