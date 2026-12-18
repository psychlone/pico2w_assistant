#ifndef TCP_CLIENT_H
#define TCP_CLIENT_H

#include <stdbool.h>

// Remember the server to talk to, e.g. "192.168.0.48". Returns false if the text is not an IP address.
bool tcp_client_set_server(const char *ip_text);

// Connect to the server, send one line of text and wait for one line back.
// Returns straight away; tcp_client_poll() prints the result when it arrives.
void tcp_client_send(const char *text);

// Call often from the main loop; it never blocks.
void tcp_client_poll(void);

#endif
