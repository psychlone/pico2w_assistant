#ifndef DHCP_SERVER_H
#define DHCP_SERVER_H

struct netif;   // lwIP's network interface; we only pass pointers, so no #include needed

// A small DHCP server: gives addresses to devices that join the Pico's own network.
// It answers ONLY on 'netif', never on the home network.
void dhcp_server_start(struct netif *netif);
void dhcp_server_stop(void);
void dhcp_server_poll(void);    // prints new clients; call from the main loop

#endif
