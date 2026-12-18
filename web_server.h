#ifndef WEB_SERVER_H
#define WEB_SERVER_H

// Start the web server on port 80. Call once, after wifi_init().
// Then open http://<the Pico's IP>/ (or http://PicoW/) in a browser.
void web_server_start(void);

// Call often from the main loop; it never blocks. Answers requests that have fully arrived.
void web_server_poll(void);

#endif
