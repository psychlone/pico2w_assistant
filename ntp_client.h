#ifndef NTP_CLIENT_H
#define NTP_CLIENT_H

// Ask a time server for the current time and set our clock from the answer.
// Returns straight away; ntp_client_poll() prints the result when it arrives.
void ntp_sync(void);

// Print the current date and time (UTC), if the clock has been set.
void ntp_print_time(void);

// Call often from the main loop; it never blocks.
void ntp_client_poll(void);

#endif
