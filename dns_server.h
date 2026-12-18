#ifndef DNS_SERVER_H
#define DNS_SERVER_H

struct netif;   // lwIP's network interface; we only pass pointers, so no #include needed

// A tiny DNS server for the Pico's own network: every name gets the Pico's address,
// so phones open the Pico's page by themselves ("captive portal").
// It answers ONLY on 'netif', never on the home network.
void dns_server_start(struct netif *netif);
void dns_server_stop(void);
void dns_server_poll(void);     // prints the names asked for; call from the main loop

#endif
