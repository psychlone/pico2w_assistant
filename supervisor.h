#ifndef SUPERVISOR_H
#define SUPERVISOR_H

#include <stdint.h>

// Keeps the Pico alive when nobody is watching:
//  - a hardware watchdog restarts it if the main loop stops running,
//  - it remembers why it last restarted,
//  - holding BOOTSEL for 5 s erases the saved settings ("factory reset").

void supervisor_init(void);     // first thing in main()
void supervisor_poll(void);     // every main-loop pass: "still alive"
void supervisor_watchdog_on(void);  // (re)start the watchdog, e.g. after the boot ROM stopped it

const char *supervisor_reset_reason(void);  // "power-on", "watchdog", "reboot" or "update"
uint32_t    supervisor_boot_count(void);    // restarts since power-on, this one included
uint32_t    supervisor_max_loop_ms(void);   // longest main-loop pass so far

void supervisor_print(void);    // shell command
void supervisor_hang(void);     // shell command: stop feeding the watchdog, to test it

#endif
