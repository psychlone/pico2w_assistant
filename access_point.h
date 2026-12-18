#ifndef ACCESS_POINT_H
#define ACCESS_POINT_H

// The Pico's own WiFi network (name and password in wifi_credentials.h).
// Runs next to the normal connection to the router: both work at the same time.
void ap_start(void);
void ap_stop(void);

#endif
