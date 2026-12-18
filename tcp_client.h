#ifndef TCP_CLIENT_H
#define TCP_CLIENT_H

#include <stdbool.h>

// Choose the server to talk to: an IP address ("192.168.0.48") or a name ("mypc.home").
// A name is looked up with DNS first; the result is printed when it arrives.
// Returns false if the lookup could not be started.
bool tcp_client_set_server(const char *name);

// Connect to the server, send one line of text and wait for one line back.
// Returns straight away; tcp_client_poll() prints the result when it arrives.
void tcp_client_send(const char *text);

// Call often from the main loop; it never blocks.
void tcp_client_poll(void);

#endif
