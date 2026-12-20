#include <stdio.h>
#include <stdlib.h>             // atoi()
#include <string.h>             // strstr(), strncmp(), strcspn(), strlen()
#include <strings.h>            // strncasecmp()
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"

#include "web_server.h"
#include "led.h"
#include "temperature.h"
#include "settings.h"
#include "supervisor.h"
#include "wifi.h"

#define WEB_PORT        80          // the standard HTTP port: browsers use it when no port is given
#define WEB_SLOTS       4           // browsers often open 2-3 connections at once
#define WEB_REQUEST_MAX 1024        // a browser's request headers are usually 400-700 bytes
#define WEB_IDLE_MS     10000       // drop connections that never send a complete request

typedef enum {
    SLOT_FREE,      // not in use
    SLOT_READING,   // connected, request still arriving
    SLOT_READY,     // the whole request has arrived (headers + body)
} slot_state_t;

// One slot per connection.
typedef struct {
    slot_state_t    state;
    struct tcp_pcb *pcb;
    ip_addr_t       ip;             // the browser's address
    ip_addr_t       local_ip;       // the Pico address it connected to (home or own network)
    uint64_t        t_start_us;
    size_t          len;
    char            request[WEB_REQUEST_MAX + 1];  // + '\0'
} slot_t;

// Shared with the lwIP callbacks (background): main loop touches it only under the lwIP lock.
static slot_t slots[WEB_SLOTS];
static struct tcp_pcb *listener = NULL;
static int    busy_refused = 0;
static int    page_count = 0;       // only used by the main loop

// Where the value of header 'name' (e.g. "Host:") starts, or NULL if there is no such header.
// Header names ignore case. The value runs to the next "\r\n".
static const char *find_header(const char *request, const char *name)
{
    size_t n = strlen(name);
    const char *p = request;
    while ((p = strstr(p, "\r\n")) != NULL) {
        p += 2;                         // start of the next header line
        if (strncmp(p, "\r\n", 2) == 0) {
            return NULL;                // empty line: the headers are over
        }
        if (strncasecmp(p, name, n) == 0) {
            p += n;
            while (*p == ' ') {
                p++;                    // skip the space after the ':'
            }
            return p;
        }
    }
    return NULL;
}

// Value of the Content-Length header, or 0 if there is none.
static int content_length(const char *request)
{
    const char *v = find_header(request, "Content-Length:");
    int n = (v != NULL) ? atoi(v) : 0;
    return n > 0 ? n : 0;
}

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

    // The headers end with an empty line: "\r\n\r\n". After that come Content-Length bytes of body
    // (none for GET). If it doesn't fit, answer what we have.
    char *end = strstr(s->request, "\r\n\r\n");
    if (end != NULL) {
        size_t header_len = (end + 4) - s->request;
        if (s->len >= header_len + content_length(s->request)) {
            s->state = SLOT_READY;
        }
    }
    if (s->len == WEB_REQUEST_MAX) {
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
            s->local_ip = newpcb->local_ip;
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

// The home page never changes: the numbers are filled in by the JavaScript at the bottom,
// which asks /api/status once a second. 'const' keeps it in flash, not RAM.
// HTML and JavaScript accept single quotes, which saves escaping every " in C.
static const char PAGE_HTML[] =
    "<!DOCTYPE html>\n"
    "<html><head><meta charset='utf-8'>\n"
    "<meta name='viewport' content='width=device-width'>\n"
    "<title>PicoW</title></head>\n"
    "<body style='font-family:sans-serif'>\n"
    "<h1>Hello from the Pico 2 W</h1>\n"
    "<p>LED: <b id='led'>?</b></p>\n"
    "<p><button onclick=\"setLed('on')\">LED on</button>\n"
    "   <button onclick=\"setLed('off')\">LED off</button></p>\n"
    "<p>Uptime: <span id='up'>?</span></p>\n"
    "<p>Chip temperature: <span id='temp'>?</span> &deg;C</p>\n"
    "<p>WiFi signal: <span id='rssi'>?</span> dBm</p>\n"
    "<p>Pages served: <span id='pages'>?</span></p>\n"
    "<p>Last restart: <span id='reset'>?</span></p>\n"
    "<p>You are: <span id='you'>?</span></p>\n"
    "<p id='state'>connecting...</p>\n"
    "<h2>Home WiFi</h2>\n"
    "<p>Saved network: <b id='ssid'>?</b> (<span id='sta'>?</span>)</p>\n"
    "<p><input id='s' placeholder='network name' maxlength='32'><br>\n"
    "   <input id='p' type='password' placeholder='password' maxlength='63'><br>\n"
    "   <button onclick='saveWifi()'>Save and connect</button></p>\n"
    "<p id='msg'></p>\n"
    "<script>\n"
    "function el(id) { return document.getElementById(id); }\n"
    "function show(s) {\n"
    "  el('led').textContent = s.led ? 'ON' : 'OFF';\n"
    "  var t = s.uptime_s;\n"
    "  el('up').textContent = Math.floor(t / 3600) + ' h ' + Math.floor(t / 60) % 60 + ' min ' + t % 60 + ' s';\n"
    "  el('temp').textContent = s.temp_c.toFixed(1);\n"
    "  el('rssi').textContent = s.rssi;\n"
    "  el('pages').textContent = s.pages;\n"
    "  el('reset').textContent = s.reset + ' (restart ' + s.boots + ' since power-on, longest loop ' + s.max_loop_ms + ' ms)';\n"
    "  el('you').textContent = s.you;\n"
    "  el('ssid').textContent = s.wifi_ssid || '(none)';\n"
    "  el('sta').textContent = s.wifi_up ? 'connected' : 'not connected';\n"
    "  el('state').textContent = 'live';\n"
    "}\n"
    "function saveWifi() {\n"
    "  var body = new URLSearchParams({ ssid: el('s').value, password: el('p').value });\n"
    "  fetch('/api/wifi', { method: 'POST', body: body })\n"
    "    .then(function (r) { return r.text(); })\n"
    "    .then(function (t) { el('msg').textContent = t; }, failed);\n"
    "}\n"
    "function failed() { el('state').textContent = 'Pico not answering'; }\n"
    "function refresh() {\n"
    "  fetch('/api/status')\n"
    "    .then(function (r) { return r.json(); })\n"
    "    .then(show, failed)\n"
    "    .finally(function () { setTimeout(refresh, 1000); });\n"
    "}\n"
    "function setLed(v) {\n"
    "  fetch('/api/led', { method: 'POST', body: 'led=' + v })\n"
    "    .then(function (r) { return r.json(); })\n"
    "    .then(show, failed);\n"
    "}\n"
    "refresh();\n"
    "</script>\n"
    "</body></html>\n";

// Fill 'out' with the current state as JSON. Returns its length.
static int build_status(char *out, size_t size, const char *visitor)
{
    uint32_t up_s = to_ms_since_boot(get_absolute_time()) / 1000;
    int32_t rssi = 0;
    cyw43_wifi_get_rssi(&cyw43_state, &rssi);

    // The SSID can be printed inside "..." safely: saving one with " or \ in it is refused.
    return snprintf(out, size,
        "{\"led\":%s,\"temp_c\":%.1f,\"uptime_s\":%lu,\"rssi\":%ld,\"pages\":%d,\"you\":\"%s\","
        "\"wifi_ssid\":\"%s\",\"wifi_up\":%s,"
        "\"reset\":\"%s\",\"boots\":%lu,\"max_loop_ms\":%lu}\n",
        led_get() ? "true" : "false", (double)temperature_read_c(), (unsigned long)up_s,
        (long)rssi, page_count, visitor, settings_get()->wifi_ssid, wifi_is_up() ? "true" : "false",
        supervisor_reset_reason(), (unsigned long)supervisor_boot_count(),
        (unsigned long)supervisor_max_loop_ms());
}

// True if this connection came in on the Pico's own network (not the home network).
static bool on_own_network(const slot_t *s)
{
    return ip_addr_eq(&s->local_ip, netif_ip_addr4(&cyw43_state.netif[CYW43_ITF_AP]));
}

// Hex digit -> value, or -1.
static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Find "name=value" in a form body like "ssid=My+Net&password=a%26b" and copy the value,
// URL-decoded ('+' -> space, "%26" -> '&'), into 'out'. Returns false if the field is missing
// or the value doesn't fit.
static bool form_value(const char *form, const char *name, char *out, size_t size)
{
    size_t n = strlen(name);
    const char *p = form;
    while (p != NULL) {
        if (strncmp(p, name, n) == 0 && p[n] == '=') {
            p += n + 1;
            size_t o = 0;
            while (*p != '\0' && *p != '&') {
                char c = *p++;
                if (c == '+') {
                    c = ' ';
                } else if (c == '%' && hex_value(p[0]) >= 0 && hex_value(p[1]) >= 0) {
                    c = (char)(hex_value(p[0]) * 16 + hex_value(p[1]));
                    p += 2;
                }
                if (o + 1 >= size) {
                    return false;               // too long
                }
                out[o++] = c;
            }
            out[o] = '\0';
            return true;
        }
        p = strchr(p, '&');                     // next field
        if (p != NULL) {
            p++;
        }
    }
    return false;
}

// Main loop only: a new home network to save, set by answer() and acted on by web_server_poll()
// after the lwIP lock is released.
static settings_t pending;
static bool       pending_save = false;

// Check and remember the WiFi form. Returns the HTTP status; 'msg' gets the text for the page.
static int take_wifi_form(const char *form, char *msg, size_t size)
{
    settings_t s;
    memset(&s, 0, sizeof s);
    if (!form_value(form, "ssid", s.wifi_ssid, sizeof s.wifi_ssid)
        || !form_value(form, "password", s.wifi_password, sizeof s.wifi_password)) {
        snprintf(msg, size, "Name or password missing or too long\n");
        return 400;
    }
    if (strpbrk(s.wifi_ssid, "\"\\") != NULL) {
        snprintf(msg, size, "Network names with \" or \\ are not supported\n");
        return 400;
    }
    size_t pw = strlen(s.wifi_password);
    if (s.wifi_ssid[0] != '\0' && pw != 0 && pw < 8) {
        snprintf(msg, size, "WiFi passwords have at least 8 characters\n");
        return 400;
    }
    pending = s;
    pending_save = true;
    if (s.wifi_ssid[0] == '\0') {
        snprintf(msg, size, "Saved: no home network.\n");
    } else {
        snprintf(msg, size, "Saved. Connecting to '%s' (this page may pause for a moment)...\n", s.wifi_ssid);
    }
    return 200;
}

static const char *reason_text(int status)
{
    switch (status) {
    case 200: return "OK";
    case 302: return "Found";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    default:  return "Error";
    }
}

// Build and queue the answer for one request. 'form' is the request body (e.g. "led=on").
// 'redirect_to' is NULL, or an address to send the browser to instead (captive portal).
// Call with the lwIP lock held. Returns the HTTP status sent;
// *bytes = how many bytes were queued, or -1 if lwIP had no room for them.
static int answer(slot_t *s, const char *method, const char *path, const char *form,
                  const char *visitor, const char *redirect_to, int *bytes)
{
    static char text[384];          // short answers that change: JSON or an error message
    char header[200];
    char location[48];
    const char *body = text;        // what to send: 'text', or the page in flash
    int body_len;
    int status = 200;
    const char *type  = "text/plain";
    const char *extra = "";         // one optional header line
    bool is_get  = strcmp(method, "GET") == 0;
    bool is_post = strcmp(method, "POST") == 0;

    if (redirect_to != NULL) {
        status = 302;
        snprintf(location, sizeof location, "Location: http://%s/\r\n", redirect_to);
        extra = location;
        body_len = snprintf(text, sizeof text, "See http://%s/\n", redirect_to);
    } else if (strcmp(path, "/") == 0 && is_get) {
        page_count++;
        body = PAGE_HTML;
        body_len = sizeof PAGE_HTML - 1;    // sizeof counts the '\0' at the end
        type = "text/html; charset=utf-8";
    } else if (strcmp(path, "/api/status") == 0 && is_get) {
        body_len = build_status(text, sizeof text, visitor);
        type = "application/json";
    } else if (strcmp(path, "/api/led") == 0 && is_post) {
        if (strcmp(form, "led=on") == 0) {
            led_set(true);
        } else if (strcmp(form, "led=off") == 0) {
            led_set(false);
        } else {
            status = 400;
        }
        if (status == 200) {
            body_len = build_status(text, sizeof text, visitor);   // answer with the new state
            type = "application/json";
        } else {
            body_len = snprintf(text, sizeof text, "Expected led=on or led=off\n");
        }
    } else if (strcmp(path, "/api/wifi") == 0 && is_post) {
        if (on_own_network(s)) {
            status = take_wifi_form(form, text, sizeof text);
        } else {
            status = 403;                   // anyone on the home network could otherwise change it
            snprintf(text, sizeof text, "Change WiFi settings from the Pico's own network\n");
        }
        body_len = strlen(text);
    } else if (strcmp(path, "/") == 0 || strcmp(path, "/api/status") == 0) {
        status = 405;                       // right path, wrong method
        extra = "Allow: GET\r\n";
        body_len = snprintf(text, sizeof text, "Use GET for %s\n", path);
    } else if (strcmp(path, "/api/led") == 0 || strcmp(path, "/api/wifi") == 0) {
        status = 405;
        extra = "Allow: POST\r\n";
        body_len = snprintf(text, sizeof text, "Use POST for %s\n", path);
    } else {
        status = 404;
        body_len = snprintf(text, sizeof text, "Nothing here: %s\n", path);
    }
    if (body == text && body_len >= (int)sizeof text) {
        body_len = sizeof text - 1;         // snprintf returns the length it WANTED; it wrote less
    }

    int header_len = snprintf(header, sizeof header,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %d\r\n"
        "%s"
        "Connection: close\r\n"
        "\r\n",
        status, reason_text(status), type, body_len, extra);

    // lwIP copies the data into its memory pool (MEM_SIZE in lwipopts.h). That can fail when
    // several answers are waiting to be acknowledged at once, so check the result.
    err_t e1 = tcp_write(s->pcb, header, header_len, TCP_WRITE_FLAG_COPY | TCP_WRITE_FLAG_MORE);
    err_t e2 = tcp_write(s->pcb, body, body_len, TCP_WRITE_FLAG_COPY);
    tcp_output(s->pcb);
    *bytes = (e1 == ERR_OK && e2 == ERR_OK) ? header_len + body_len : -1;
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
        static char form[320];                      // static: kept off the stack (the WiFi form is long)
        char method[8], path[48], visitor[16], host[48], here[16];
        bool ready = false, idle = false, captive = false;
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
            // The body starts after the empty line (empty for GET).
            const char *b = strstr(s->request, "\r\n\r\n");
            b = (b != NULL) ? b + 4 : "";
            snprintf(form, sizeof form, "%.*s", (int)strcspn(b, "\r\n"), b);
            ipaddr_ntoa_r(&s->ip, visitor, sizeof visitor);
            // Which site the browser thinks it is talking to: the Host header.
            const char *h = find_header(s->request, "Host:");
            snprintf(host, sizeof host, "%.*s", h != NULL ? (int)strcspn(h, "\r\n") : 0, h != NULL ? h : "");

            // On the Pico's own network every name leads here (dns_server.c). A request for some
            // other site is a phone checking for internet: send it to our page instead.
            ipaddr_ntoa_r(&s->local_ip, here, sizeof here);
            captive = on_own_network(s) && strcmp(host, here) != 0;

            status = answer(s, method, path, form, visitor, captive ? here : NULL, &bytes);
            took_us = time_us_64() - s->t_start_us;
            close_slot(s);                          // Connection: close = one request per connection
            if (strcmp(path, "/api/wifi") == 0) {
                strcpy(form, "form hidden: it holds a password");
            }
        } else if (s->state == SLOT_READING && time_us_64() - s->t_start_us > WEB_IDLE_MS * 1000ull) {
            idle = true;
            ipaddr_ntoa_r(&s->ip, visitor, sizeof visitor);
            close_slot(s);
        }
        cyw43_arch_lwip_end();

        // An open page asks /api/status every second: don't print those unless they fail.
        bool quiet = status == 200 && bytes >= 0 && strcmp(path, "/api/status") == 0;
        if (ready && bytes < 0) {
            printf("[web] %s %s %s -> %d NOT SENT (lwIP out of memory)\n", visitor, method, path, status);
        } else if (ready && !quiet) {
            printf("[web] %s %s %s%s%s%s%s -> %d (%d bytes, %.1f ms after connect)\n",
                   visitor, method, captive ? host : "", path,        // show the site, if redirected
                   form[0] ? " [" : "", form, form[0] ? "]" : "",     // show the form data, if any
                   status, bytes, took_us / 1000.0);
        } else if (idle) {
            printf("[web] %s sent nothing for %d s: closed\n", visitor, WEB_IDLE_MS / 1000);
        }
    }

    // A new home network arrived: save it and reconnect. Done here, outside the lwIP lock,
    // because writing flash stops everything (interrupts too) for a few tens of ms.
    if (pending_save) {
        pending_save = false;
        if (settings_save(&pending)) {
            wifi_stop();
            wifi_start();                   // uses the new settings (or does nothing if none)
        }
    }
}
