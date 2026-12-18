#ifndef WIFI_H
#define WIFI_H

#include <stdbool.h>

// Power up the CYW43 chip and put it in station (client) mode.
// Returns false if the chip could not be started.
bool wifi_init(void);

// Shell commands
void wifi_scan(void);         // list the networks in range
void wifi_connect(void);      // join the network from wifi_credentials.h and get an IP by DHCP
void wifi_disconnect(void);   // leave the network
void wifi_info(void);         // MAC address, link status and IP address

#endif
