#include "pico/stdlib.h"
#include "hardware/sync.h"              // save_and_disable_interrupts()
#include "hardware/structs/ioqspi.h"    // the flash chip's pins
#include "hardware/structs/sio.h"       // reading pin levels

#include "bootsel.h"

#define CS_PIN_INDEX    1               // QSPI_SS: the flash chip-select line, index 1 of the QSPI pins

// The button is wired to the flash chip-select line: pressing it pulls that line low.
// To read it we must briefly stop driving the line, and while it isn't driven the flash
// can't be used. So this function runs from RAM (not flash) with interrupts off.
bool __no_inline_not_in_flash_func(bootsel_pressed)(void)
{
    uint32_t irq = save_and_disable_interrupts();

    // Stop driving chip-select (output-enable override = "off"); the line now floats high
    // through its pull-up, unless the button pulls it low.
    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_LOW << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);

    for (volatile int i = 0; i < 1000; i++) {
        // give the line a few microseconds to settle ('volatile' stops the compiler removing this loop)
    }

    bool pressed = (sio_hw->gpio_hi_in & SIO_GPIO_HI_IN_QSPI_CSN_BITS) == 0;   // low = pressed

    // Hand chip-select back to the flash interface.
    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_NORMAL << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);

    restore_interrupts(irq);
    return pressed;
}
