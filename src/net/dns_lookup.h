#ifndef DNS_LOOKUP_H
#define DNS_LOOKUP_H

#include <stdbool.h>
#include "lwip/ip_addr.h"       // ip_addr_t

// The function called when a lookup finishes. ip is NULL if the name could not be found.
// It runs from dns_lookup_poll(), i.e. in the main loop, not in the background.
typedef void (*dns_lookup_done_fn)(const char *name, const ip_addr_t *ip);

// Start turning a name (e.g. "example.com") into an IP address. An IP address in text form
// (e.g. "192.168.0.48") also works and finishes at once. done may be NULL (just print the result).
// Returns false if the lookup could not be started.
bool dns_lookup_start(const char *name, dns_lookup_done_fn done);

// Call often from the main loop; it never blocks.
void dns_lookup_poll(void);

#endif
