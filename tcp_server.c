#include <stdio.h>
#include <string.h>             // strchr(), memcpy(), memmove(), strcmp()
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"           // lwIP's raw TCP API: tcp_bind, tcp_listen, tcp_accept...

#include "tcp_server.h"

#define SERVER_PORT     4242        // the port clients connect to
#define SERVER_LINE_MAX 64          // longest line we keep from a client

// Shared with the lwIP callbacks (background): main loop touches it only under the lwIP lock.
static struct tcp_pcb *listener = NULL;     // the "front door": waits for new connections
static struct tcp_pcb *client = NULL;       // the one connected client (NULL = nobody)
static ip_addr_t       client_ip;
static u16_t           client_port;
static char            rx[SERVER_LINE_MAX + 1];   // bytes received but not handled yet, + '\0'
static size_t          rx_len;
static bool            new_client = false;  // events set by the callbacks, cleared by poll
static bool            client_left = false;
static err_t           client_error = ERR_OK;
static int             refused = 0;

// ---------------------------------------------------------------------------
// Callbacks: lwIP calls these from the background when something happens
// ---------------------------------------------------------------------------

// Data arrived. p == NULL means the client closed its side of the connection.
static err_t on_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    if (p == NULL) {
        client_left = true;
        return ERR_OK;
    }

    size_t room = SERVER_LINE_MAX - rx_len;
    size_t n = p->tot_len < room ? p->tot_len : room;   // extra bytes are dropped
    pbuf_copy_partial(p, rx + rx_len, n, 0);
    rx_len += n;
    rx[rx_len] = '\0';

    tcp_recved(tpcb, p->tot_len);   // we have taken the data: the client may send more
    pbuf_free(p);
    return ERR_OK;
}

// The connection broke (reset by the client, or lost). lwIP has ALREADY freed it.
static void on_err(void *arg, err_t err)
{
    client = NULL;
    client_error = err;
}

// A client finished the three-way handshake. newpcb is a NEW pcb just for this connection;
// the listener keeps waiting for more.
static err_t on_accept(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    if (err != ERR_OK || newpcb == NULL) {
        return ERR_VAL;
    }
    if (client != NULL) {           // keep it simple: one client at a time
        refused++;
        tcp_abort(newpcb);          // sends a reset to the second client
        return ERR_ABRT;            // must return ERR_ABRT after tcp_abort() in a callback
    }

    client = newpcb;
    client_ip = newpcb->remote_ip;
    client_port = newpcb->remote_port;
    rx_len = 0;
    rx[0] = '\0';
    tcp_recv(client, on_recv);
    tcp_err(client, on_err);
    new_client = true;
    return ERR_OK;
}

// ---------------------------------------------------------------------------
// Main-loop side
// ---------------------------------------------------------------------------

void tcp_server_start(void)
{
    cyw43_arch_lwip_begin();
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (pcb == NULL) {
        printf("[server] out of memory\n");
        cyw43_arch_lwip_end();
        return;
    }

    err_t err = tcp_bind(pcb, IP_ANY_TYPE, SERVER_PORT);    // any of our addresses, this port
    if (err != ERR_OK) {
        printf("[server] cannot use port %d (%d)\n", SERVER_PORT, err);
        tcp_close(pcb);
        cyw43_arch_lwip_end();
        return;
    }

    // tcp_listen() swaps pcb for a smaller "listen-only" pcb and frees the old one.
    listener = tcp_listen(pcb);
    if (listener == NULL) {
        printf("[server] out of memory\n");
        tcp_close(pcb);
        cyw43_arch_lwip_end();
        return;
    }
    tcp_accept(listener, on_accept);
    cyw43_arch_lwip_end();

    printf("[server] listening on port %d\n", SERVER_PORT);
}

// Call with the lwIP lock held.
static void close_client(void)
{
    if (client == NULL) {
        return;
    }
    tcp_recv(client, NULL);
    tcp_err(client, NULL);
    if (tcp_close(client) != ERR_OK) {
        tcp_abort(client);
    }
    client = NULL;
}

// Call with the lwIP lock held. Moves one complete line out of rx[] into line[].
static bool take_line(char *line)
{
    char *end = strchr(rx, '\n');
    if (end == NULL && rx_len < SERVER_LINE_MAX) {
        return false;               // no complete line yet
    }
    size_t n = end ? (size_t)(end - rx) : rx_len;  // length without the '\n'
    memcpy(line, rx, n);
    line[n] = '\0';
    if (n > 0 && line[n - 1] == '\r') {             // accept "\r\n" endings too
        line[n - 1] = '\0';
    }

    size_t used = end ? n + 1 : n;                  // also remove the '\n'
    memmove(rx, rx + used, rx_len - used + 1);      // shift the rest (and its '\0') to the front
    rx_len -= used;
    return true;
}

void tcp_server_poll(void)
{
    char line[SERVER_LINE_MAX + 1];
    char who[32];

    // 1. Copy out what happened, under the lock.
    cyw43_arch_lwip_begin();
    bool  connected = new_client;
    bool  got_line  = take_line(line);
    bool  left      = client_left;
    err_t error     = client_error;
    int   n_refused = refused;
    new_client = false;
    client_left = false;
    client_error = ERR_OK;
    refused = 0;
    snprintf(who, sizeof who, "%s:%u", ipaddr_ntoa(&client_ip), client_port);
    cyw43_arch_lwip_end();

    // 2. Print it, without the lock.
    if (connected) {
        printf("[server] %s connected\n", who);
    }
    if (n_refused > 0) {
        printf("[server] refused %d extra client(s): one at a time\n", n_refused);
    }
    if (got_line) {
        printf("[server] %s says '%s'\n", who, line);
    }

    // 3. Answer the line, or tidy up a closed connection, under the lock again.
    cyw43_arch_lwip_begin();
    if (got_line && client != NULL) {
        char reply[SERVER_LINE_MAX + 48];
        uint32_t ms = to_ms_since_boot(get_absolute_time());
        snprintf(reply, sizeof reply, "Pico got '%s' at uptime %lu.%03lu s\n",
                 line, (unsigned long)(ms / 1000), (unsigned long)(ms % 1000));
        tcp_write(client, reply, strlen(reply), TCP_WRITE_FLAG_COPY);
        tcp_output(client);
        if (strcmp(line, "bye") == 0) {
            left = true;            // the Pico hangs up this time
        }
    }
    if (left) {
        close_client();
    }
    cyw43_arch_lwip_end();

    if (left) {
        printf("[server] %s disconnected\n", who);
    }
    if (error != ERR_OK) {
        printf("[server] %s connection lost (%d)\n", who, error);
    }
}
