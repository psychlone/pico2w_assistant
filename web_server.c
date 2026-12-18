#include <stdio.h>
#include <string.h>             // strstr(), strncmp(), strcspn(), strlen()
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"

#include "web_server.h"
#include "led.h"

#define WEB_PORT        80          // the standard HTTP port: browsers use it when no port is given
#define WEB_SLOTS       4           // browsers often open 2-3 connections at once
#define WEB_REQUEST_MAX 1024        // a browser's request headers are usually 400-700 bytes
#define WEB_IDLE_MS     10000       // drop connections that never send a complete request

typedef enum {
    SLOT_FREE,      // not in use
    SLOT_READING,   // connected, request still arriving
    SLOT_READY,     // the whole request has arrived ("\r\n\r\n" seen)
} slot_state_t;

// One slot per connection.
typedef struct {
    slot_state_t    state;
    struct tcp_pcb *pcb;
    ip_addr_t       ip;
    uint64_t        t_start_us;
    size_t          len;
    char            request[WEB_REQUEST_MAX + 1];  // + '\0'
} slot_t;

// Shared with the lwIP callbacks (background): main loop touches it only under the lwIP lock.
static slot_t slots[WEB_SLOTS];
static struct tcp_pcb *listener = NULL;
static int    busy_refused = 0;
static int    page_count = 0;       // only used by the main loop

// ---------------------------------------------------------------------------
// Callbacks: lwIP calls these from the background. 'arg' is the slot (set with tcp_arg).
// ---------------------------------------------------------------------------

static err_t on_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    slot_t *s = (slot_t *)arg;
    if (p == NULL) {                // the browser closed before we answered
        s->state = SLOT_READY;      // let the main loop tidy up
        s->len = 0;
        return ERR_OK;
    }

    size_t room = WEB_REQUEST_MAX - s->len;
    size_t n = p->tot_len < room ? p->tot_len : room;
    pbuf_copy_partial(p, s->request + s->len, n, 0);
    s->len += n;
    s->request[s->len] = '\0';
    tcp_recved(tpcb, p->tot_len);
    pbuf_free(p);

    // The request ends with an empty line: "\r\n\r\n". If it doesn't fit, answer what we have.
    if (strstr(s->request, "\r\n\r\n") != NULL || s->len == WEB_REQUEST_MAX) {
        s->state = SLOT_READY;
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    slot_t *s = (slot_t *)arg;
    s->pcb = NULL;                  // lwIP has already freed it
    s->state = SLOT_FREE;
}

static err_t on_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    if (err != ERR_OK || newpcb == NULL) {
        return ERR_VAL;
    }
    for (int i = 0; i < WEB_SLOTS; i++) {
        slot_t *s = &slots[i];
        if (s->state == SLOT_FREE) {
            s->state = SLOT_READING;
            s->pcb = newpcb;
            s->ip = newpcb->remote_ip;
            s->t_start_us = time_us_64();
            s->len = 0;
            s->request[0] = '\0';
            tcp_arg(newpcb, s);     // lwIP passes 's' back to every callback of this connection
            tcp_recv(newpcb, on_recv);
            tcp_err(newpcb, on_err);
            return ERR_OK;
        }
    }
    busy_refused++;                 // all slots in use
    tcp_abort(newpcb);
    return ERR_ABRT;
}

// ---------------------------------------------------------------------------
// Main-loop side
// ---------------------------------------------------------------------------

void web_server_start(void)
{
    cyw43_arch_lwip_begin();
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (pcb == NULL || tcp_bind(pcb, IP_ANY_TYPE, WEB_PORT) != ERR_OK) {
        printf("[web] cannot use port %d\n", WEB_PORT);
        if (pcb != NULL) {
            tcp_close(pcb);
        }
        cyw43_arch_lwip_end();
        return;
    }
    listener = tcp_listen(pcb);     // frees pcb and returns a listen-only pcb
    if (listener == NULL) {
        printf("[web] out of memory\n");
        tcp_close(pcb);
        cyw43_arch_lwip_end();
        return;
    }
    tcp_accept(listener, on_accept);
    cyw43_arch_lwip_end();
    printf("[web] listening on port %d\n", WEB_PORT);
}

// Call with the lwIP lock held. Frees the slot; data already queued is still sent.
static void close_slot(slot_t *s)
{
    if (s->pcb != NULL) {
        tcp_arg(s->pcb, NULL);
        tcp_recv(s->pcb, NULL);
        tcp_err(s->pcb, NULL);
        if (tcp_close(s->pcb) != ERR_OK) {
            tcp_abort(s->pcb);
        }
        s->pcb = NULL;
    }
    s->state = SLOT_FREE;
}

// Fill 'body' with the home page. Returns its length.
static int build_page(char *body, size_t size, const char *visitor)
{
    uint32_t up_s = to_ms_since_boot(get_absolute_time()) / 1000;
    int32_t rssi = 0;
    cyw43_wifi_get_rssi(&cyw43_state, &rssi);

    return snprintf(body, size,
        "<!DOCTYPE html>\n"
        "<html><head><meta charset=\"utf-8\">\n"
        "<meta name=\"viewport\" content=\"width=device-width\">\n"
        "<title>PicoW</title></head>\n"
        "<body style=\"font-family:sans-serif\">\n"
        "<h1>Hello from the Pico 2 W</h1>\n"
        "<p>LED: <b>%s</b></p>\n"
        "<p><a href=\"/led/on\"><button>LED on</button></a>\n"
        "   <a href=\"/led/off\"><button>LED off</button></a></p>\n"
        "<p>Uptime: %lu h %02lu min %02lu s</p>\n"
        "<p>WiFi signal: %ld dBm</p>\n"
        "<p>Pages served: %d</p>\n"
        "<p>You are: %s</p>\n"
        "<p><a href=\"/\">Refresh</a></p>\n"
        "</body></html>\n",
        led_get() ? "ON" : "OFF",
        (unsigned long)(up_s / 3600), (unsigned long)(up_s / 60 % 60), (unsigned long)(up_s % 60),
        (long)rssi, page_count, visitor);
}

// Build and queue the answer for one request. Call with the lwIP lock held.
// Returns the HTTP status sent; *bytes = how many bytes were queued.
static int answer(slot_t *s, const char *method, const char *path, const char *visitor, int *bytes)
{
    static char body[1024];         // static: too big to put on the stack comfortably
    char header[160];
    int status;
    int body_len;

    if (strcmp(method, "GET") != 0) {
        status = 405;
        body_len = snprintf(body, sizeof body, "Only GET is supported\n");
    } else if (strcmp(path, "/") == 0 || strcmp(path, "/led/on") == 0 || strcmp(path, "/led/off") == 0) {
        if (strcmp(path, "/led/on") == 0) {
            led_set(true);
        } else if (strcmp(path, "/led/off") == 0) {
            led_set(false);
        }
        status = 200;
        page_count++;
        body_len = build_page(body, sizeof body, visitor);
    } else {
        status = 404;
        body_len = snprintf(body, sizeof body, "Nothing here: %s\n", path);
    }
    if (body_len >= (int)sizeof body) {
        body_len = sizeof body - 1;     // snprintf returns the length it WANTED; it wrote less
    }

    const char *reason = status == 200 ? "OK" : status == 404 ? "Not Found" : "Method Not Allowed";
    const char *type   = status == 200 ? "text/html; charset=utf-8" : "text/plain";
    int header_len = snprintf(header, sizeof header,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %d\r\n"
        "Connection: close\r\n"
        "\r\n",
        status, reason, type, body_len);

    tcp_write(s->pcb, header, header_len, TCP_WRITE_FLAG_COPY | TCP_WRITE_FLAG_MORE);
    tcp_write(s->pcb, body, body_len, TCP_WRITE_FLAG_COPY);
    tcp_output(s->pcb);
    *bytes = header_len + body_len;
    return status;
}

void web_server_poll(void)
{
    cyw43_arch_lwip_begin();
    int refused = busy_refused;
    busy_refused = 0;
    cyw43_arch_lwip_end();
    if (refused > 0) {
        printf("[web] refused %d connection(s): all %d slots busy\n", refused, WEB_SLOTS);
    }

    for (int i = 0; i < WEB_SLOTS; i++) {
        slot_t *s = &slots[i];
        char method[8], path[48], visitor[16];
        bool ready = false, idle = false;
        int status = 0, bytes = 0;
        uint64_t took_us = 0;

        cyw43_arch_lwip_begin();
        if (s->state == SLOT_READY && s->len == 0) {
            close_slot(s);                          // closed without asking for anything
        } else if (s->state == SLOT_READY) {
            ready = true;
            // The first line looks like "GET /path HTTP/1.1": split it at the spaces.
            char *p = s->request;
            size_t m = strcspn(p, " ");             // length of the first word
            snprintf(method, sizeof method, "%.*s", (int)m, p);
            p += m;
            if (*p == ' ') {
                p++;
            }
            snprintf(path, sizeof path, "%.*s", (int)strcspn(p, " \r\n"), p);
            ipaddr_ntoa_r(&s->ip, visitor, sizeof visitor);

            status = answer(s, method, path, visitor, &bytes);
            took_us = time_us_64() - s->t_start_us;
            close_slot(s);                          // Connection: close = one request per connection
        } else if (s->state == SLOT_READING && time_us_64() - s->t_start_us > WEB_IDLE_MS * 1000ull) {
            idle = true;
            ipaddr_ntoa_r(&s->ip, visitor, sizeof visitor);
            close_slot(s);
        }
        cyw43_arch_lwip_end();

        if (ready) {
            printf("[web] %s %s %s -> %d (%d bytes, %.1f ms after connect)\n",
                   visitor, method, path, status, bytes, took_us / 1000.0);
        } else if (idle) {
            printf("[web] %s sent nothing for %d s: closed\n", visitor, WEB_IDLE_MS / 1000);
        }
    }
}
