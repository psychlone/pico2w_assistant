#ifndef TCP_SERVER_H
#define TCP_SERVER_H

// Start listening for TCP connections on port 4242. Call once, after wifi_init().
// Works before WiFi is connected: connections are accepted once the Pico has an IP address.
void tcp_server_start(void);

// Call often from the main loop; it never blocks.
// Prints what the client sends and answers each line with one line.
void tcp_server_poll(void);

#endif
