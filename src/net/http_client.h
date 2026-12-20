#ifndef HTTP_CLIENT_H
#define HTTP_CLIENT_H

// Fetch a web page over plain HTTP (port 80) and print the start of the answer.
// url is "host" or "host/path", e.g. "example.com" or "httpbin.org/get" ("http://" is optional).
// Returns straight away; http_client_poll() prints the result when it arrives.
void http_get(const char *url);

// Call often from the main loop; it never blocks.
void http_client_poll(void);

#endif
