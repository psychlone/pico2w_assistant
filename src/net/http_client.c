#include <stdio.h>
#include <stdlib.h>             // atoi()
#include <string.h>             // strncmp(), strchr(), strstr(), strlen()
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"

#include "http_client.h"
#include "dns_lookup.h"

#define HTTP_PORT         80        // plain HTTP; HTTPS (443) needs encryption
#define HTTP_TIMEOUT_MS   10000     // give up if the whole download takes longer
#define HTTP_HOST_MAX     40
#define HTTP_PATH_MAX     40
#define HTTP_KEEP_MAX     1024      // keep (and print) only the first part of the answer

typedef enum {
    HTTP_IDLE,      // nothing in progress
    HTTP_LOOKUP,    // waiting for DNS to find the host
    HTTP_BUSY,      // connecting, sending the request, or receiving
    HTTP_DONE,      // the server closed the connection: the answer is complete
    HTTP_FAILED,    // refused, reset, or no route
} http_job_t;

// Shared with the lwIP callbacks (background): main loop touches it only under the lwIP lock.
static http_job_t      job = HTTP_IDLE;
static err_t           fail_reason;
static struct tcp_pcb *pcb = NULL;
static char            host[HTTP_HOST_MAX + 1];
static char            path[HTTP_PATH_MAX + 1];
static char            request[200];
static char            response[HTTP_KEEP_MAX + 1];   // + '\0'
static size_t          kept_len;                      // bytes stored in response[]
static uint32_t        total_len;                     // bytes received in total
static uint64_t        t_start_us, t_connected_us, t_first_byte_us, t_end_us;

// ---------------------------------------------------------------------------
// Callbacks (background)
// ---------------------------------------------------------------------------

static err_t on_connected(void *arg, struct tcp_pcb *tpcb, err_t err)
{
    t_connected_us = time_us_64();
    err = tcp_write(tpcb, request, strlen(request), TCP_WRITE_FLAG_COPY);
    if (err == ERR_OK) {
        err = tcp_output(tpcb);
    }
    if (err != ERR_OK) {
        fail_reason = err;
        job = HTTP_FAILED;
    }
    return ERR_OK;
}

static err_t on_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    if (p == NULL) {                // "Connection: close": the server closes when it has sent everything
        t_end_us = time_us_64();
        job = HTTP_DONE;
        return ERR_OK;
    }

    if (total_len == 0) {
        t_first_byte_us = time_us_64();
    }
    total_len += p->tot_len;

    size_t room = HTTP_KEEP_MAX - kept_len;     // keep what fits, count the rest
    size_t n = p->tot_len < room ? p->tot_len : room;
    pbuf_copy_partial(p, response + kept_len, n, 0);
    kept_len += n;
    response[kept_len] = '\0';

    tcp_recved(tpcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    pcb = NULL;                     // lwIP has already freed the connection
    fail_reason = err;
    job = HTTP_FAILED;
}

// ---------------------------------------------------------------------------
// Main-loop side
// ---------------------------------------------------------------------------

// Call with the lwIP lock held.
static void close_connection(void)
{
    if (pcb == NULL) {
        return;
    }
    tcp_recv(pcb, NULL);
    tcp_err(pcb, NULL);
    if (tcp_close(pcb) != ERR_OK) {
        tcp_abort(pcb);
    }
    pcb = NULL;
}

// Called by the DNS module (from the main loop) once the host's address is known.
static void on_host_found(const char *name, const ip_addr_t *ip)
{
    if (ip == NULL) {
        printf("[http] cannot find '%s'\n", name);
        job = HTTP_IDLE;
        return;
    }

    cyw43_arch_lwip_begin();
    pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (pcb == NULL) {
        printf("[http] no memory for a new connection\n");
        job = HTTP_IDLE;
        cyw43_arch_lwip_end();
        return;
    }
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    job = HTTP_BUSY;
    err_t err = tcp_connect(pcb, ip, HTTP_PORT, on_connected);
    if (err != ERR_OK) {
        printf("[http] could not connect (%d)\n", err);
        close_connection();
        job = HTTP_IDLE;
    } else {
        printf("[http] connecting to %s:%d\n", ipaddr_ntoa(ip), HTTP_PORT);
    }
    cyw43_arch_lwip_end();
}

void http_get(const char *url)
{
    if (job != HTTP_IDLE) {
        printf("busy with the last request\n");
        return;
    }

    // Split "host/path" into its two parts.
    if (strncmp(url, "https://", 8) == 0) {
        printf("https is not supported (it needs encryption, TLS)\n");
        return;
    }
    if (strncmp(url, "http://", 7) == 0) {
        url += 7;                                   // skip the prefix
    }
    const char *slash = strchr(url, '/');           // NULL if there is no path
    size_t host_len = slash ? (size_t)(slash - url) : strlen(url);
    if (host_len == 0 || host_len > HTTP_HOST_MAX) {
        printf("bad host name\n");
        return;
    }
    memcpy(host, url, host_len);
    host[host_len] = '\0';
    snprintf(path, sizeof path, "%s", slash ? slash : "/");

    // The request: a few lines of text, each ending in \r\n, then an empty line.
    snprintf(request, sizeof request,
             "GET %s HTTP/1.1\r\n"
             "Host: %s\r\n"
             "User-Agent: pico2w\r\n"
             "Connection: close\r\n"
             "\r\n",
             path, host);

    kept_len = 0;
    total_len = 0;
    response[0] = '\0';
    t_start_us = time_us_64();
    job = HTTP_LOOKUP;
    printf("[http] GET http://%s%s\n", host, path);
    if (!dns_lookup_start(host, on_host_found)) {
        job = HTTP_IDLE;
    }
}

void http_client_poll(void)
{
    cyw43_arch_lwip_begin();
    http_job_t result = job;
    bool timed_out = (job == HTTP_LOOKUP || job == HTTP_BUSY) &&
                     time_us_64() - t_start_us > HTTP_TIMEOUT_MS * 1000ull;
    if (result == HTTP_DONE || result == HTTP_FAILED || timed_out) {
        close_connection();
        job = HTTP_IDLE;
    }
    cyw43_arch_lwip_end();

    if (timed_out) {
        printf("[http] no complete answer after %d ms (got %lu bytes)\n",
               HTTP_TIMEOUT_MS, (unsigned long)total_len);
        return;
    }
    if (result == HTTP_FAILED) {
        printf("[http] failed (%d)\n", fail_reason);
        return;
    }
    if (result != HTTP_DONE) {
        return;
    }

    // The answer: status line, headers, an empty line, then the body.
    printf("----- first %u of %lu bytes -----\n%s\n-----\n",
           (unsigned)kept_len, (unsigned long)total_len, response);

    // "HTTP/1.1 200 OK": the status number starts at character 9.
    // (sscanf() could do this too, but it adds about 50 KB of library code.)
    int status = 0;
    if (kept_len > 12 && strncmp(response, "HTTP/", 5) == 0) {
        status = atoi(response + 9);
    }
    char *body = strstr(response, "\r\n\r\n");      // the empty line between headers and body
    int header_len = body ? (int)(body - response) + 4 : -1;

    printf("[http] status %d, %lu bytes (headers %d)\n", status, (unsigned long)total_len, header_len);
    printf("[http] connected %.0f ms, first byte %.0f ms, done %.0f ms\n",
           (t_connected_us - t_start_us) / 1000.0,
           (t_first_byte_us - t_start_us) / 1000.0,
           (t_end_us - t_start_us) / 1000.0);
}
