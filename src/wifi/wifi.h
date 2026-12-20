#ifndef WIFI_H
#define WIFI_H

#include <stdbool.h>

// Power up the CYW43 chip and put it in station (client) mode.
// Returns false if the chip could not be started.
bool wifi_init(void);

// Run the connection state machine. Call this often from the main loop; it never blocks.
void wifi_poll(void);

// Connection control
void wifi_start(void);        // connect to the saved home network (settings.h) and keep reconnecting
void wifi_stop(void);         // disconnect and stop reconnecting
void wifi_drop(void);         // break the link without stopping (to test reconnecting)
bool wifi_is_up(void);        // true when connected with an IP address

// Shell commands
void wifi_scan(void);             // list the networks in range
void wifi_info(void);             // MAC address, state, link status and IP address
void wifi_power_save(bool on);    // radio power saving on (default) or off

#endif
