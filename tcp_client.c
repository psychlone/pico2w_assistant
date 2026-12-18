#include <stdio.h>
#include <string.h>             // strlen(), strchr(), strcspn()
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"           // lwIP's raw TCP API: tcp_new, tcp_connect, tcp_write...

#include "tcp_client.h"
#include "wifi.h"
#include "dns_lookup.h"

#define TCP_SERVER_PORT   5000      // must match the port the PC server listens on
#define TCP_TIMEOUT_MS    5000      // give up if the whole exchange takes longer
#define TCP_MESSAGE_MAX   64        // longest line we send
#define TCP_REPLY_MAX     128       // longest reply we keep

typedef enum {
    TCP_IDLE,       // nothing in progress
    TCP_BUSY,       // connecting, sending, or waiting for the reply
    TCP_DONE,       // the reply arrived (or the server closed the connection)
    TCP_FAILED,     // refused, reset, or no route
} tcp_job_t;

// Rule: everything below is shared with the lwIP callbacks, which run in the background.
// The main loop only touches it while holding the lwIP lock (cyw43_arch_lwip_begin/end).
static tcp_job_t       job = TCP_IDLE;
static err_t           fail_reason;
static struct tcp_pcb *pcb = NULL;               // lwIP's record of our connection
static ip_addr_t       server_ip;
static bool            server_set = false;
static char            message[TCP_MESSAGE_MAX + 2];   // text + '\n' + '\0'
static char            reply[TCP_REPLY_MAX + 1];       // + '\0'
static size_t          reply_len;
static uint64_t        t_start_us, t_connected_us, t_reply_us;

static const char *err_name(err_t err)
{
    switch (err) {
    case ERR_RST:  return "connection refused or reset (is the server running?)";
    case ERR_ABRT: return "connection aborted";
    case ERR_CLSD: return "connection closed";
    case ERR_RTE:  return "no route to that address";
    case ERR_MEM:  return "out of memory";
    default:       return "error";
    }
}

// ---------------------------------------------------------------------------
// Callbacks: lwIP calls these from the background when something happens
// ---------------------------------------------------------------------------

// The three-way handshake finished: the connection is open, so send our line.
static err_t on_connected(void *arg, struct tcp_pcb *tpcb, err_t err)
{
    t_connected_us = time_us_64();
    // COPY: lwIP copies the bytes into its own buffer, so ours may change afterwards
    err = tcp_write(tpcb, message, strlen(message), TCP_WRITE_FLAG_COPY);
    if (err == ERR_OK) {
        err = tcp_output(tpcb);     // send now instead of waiting for more data
    }
    if (err != ERR_OK) {
        fail_reason = err;
        job = TCP_FAILED;
    }
    return ERR_OK;
}

// Data arrived. p == NULL means the server closed its side of the connection.
static err_t on_recv(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err)
{
    if (p == NULL) {
        t_reply_us = time_us_64();
        job = TCP_DONE;
        return ERR_OK;
    }

    // A pbuf can be a chain of pieces; pbuf_copy_partial() walks the chain for us.
    size_t room = TCP_REPLY_MAX - reply_len;
    size_t n = p->tot_len < room ? p->tot_len : room;
    pbuf_copy_partial(p, reply + reply_len, n, 0);
    reply_len += n;
    reply[reply_len] = '\0';

    tcp_recved(tpcb, p->tot_len);   // we have used the data: lets the server send more
    pbuf_free(p);                   // give the buffer back to lwIP

    if (strchr(reply, '\n') != NULL || reply_len == TCP_REPLY_MAX) {   // a whole line (or full)
        t_reply_us = time_us_64();
        job = TCP_DONE;
    }
    return ERR_OK;
}

// Something went wrong. lwIP has ALREADY freed the connection, so forget our pointer.
static void on_err(void *arg, err_t err)
{
    pcb = NULL;
    fail_reason = err;
    job = TCP_FAILED;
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
    tcp_recv(pcb, NULL);            // no more callbacks for this connection
    tcp_err(pcb, NULL);
    if (tcp_close(pcb) != ERR_OK) { // close can fail if lwIP is out of memory...
        tcp_abort(pcb);             // ...then drop it hard (sends a reset)
    }
    pcb = NULL;
}

// Called by the DNS module (from the main loop) when the server's name has been looked up.
static void on_server_found(const char *name, const ip_addr_t *ip)
{
    if (ip == NULL) {
        printf("server not changed\n");
        return;
    }
    server_ip = *ip;
    server_set = true;
    printf("server is %s port %d\n", ipaddr_ntoa(&server_ip), TCP_SERVER_PORT);
}

bool tcp_client_set_server(const char *name)
{
    server_set = false;                         // no sending until the new address is known
    return dns_lookup_start(name, on_server_found);
}

void tcp_client_send(const char *text)
{
    if (!server_set) {
        printf("set the server first: server <ip>\n");
        return;
    }
    if (!wifi_is_up()) {
        printf("WiFi is not connected\n");
        return;
    }

    cyw43_arch_lwip_begin();
    if (job != TCP_IDLE) {
        printf("busy with the last message\n");
        cyw43_arch_lwip_end();
        return;
    }

    snprintf(message, sizeof message, "%s\n", text);   // the server reads up to '\n'
    reply_len = 0;
    reply[0] = '\0';

    pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (pcb == NULL) {
        printf("[tcp] no memory for a new connection\n");
        cyw43_arch_lwip_end();
        return;
    }
    tcp_recv(pcb, on_recv);         // register the callbacks before connecting
    tcp_err(pcb, on_err);

    t_start_us = time_us_64();
    job = TCP_BUSY;
    err_t err = tcp_connect(pcb, &server_ip, TCP_SERVER_PORT, on_connected);   // sends SYN
    if (err != ERR_OK) {
        printf("[tcp] could not connect: %s (%d)\n", err_name(err), err);
        close_connection();
        job = TCP_IDLE;
    } else {
        printf("[tcp] connecting to %s:%d\n", ipaddr_ntoa(&server_ip), TCP_SERVER_PORT);
    }
    cyw43_arch_lwip_end();
}

void tcp_client_poll(void)
{
    cyw43_arch_lwip_begin();

    if (job == TCP_DONE) {
        reply[strcspn(reply, "\r\n")] = '\0';          // cut the line ending off for printing
        printf("[tcp] connected in %.1f ms, reply after %.1f ms\n",
               (t_connected_us - t_start_us) / 1000.0, (t_reply_us - t_start_us) / 1000.0);
        printf("[tcp] reply: '%s'\n", reply);
        close_connection();
        job = TCP_IDLE;
    } else if (job == TCP_FAILED) {
        printf("[tcp] failed: %s (%d)\n", err_name(fail_reason), fail_reason);
        close_connection();
        job = TCP_IDLE;
    } else if (job == TCP_BUSY && time_us_64() - t_start_us > TCP_TIMEOUT_MS * 1000ull) {
        printf("[tcp] no answer after %d ms (firewall? wrong IP?)\n", TCP_TIMEOUT_MS);
        close_connection();
        job = TCP_IDLE;
    }

    cyw43_arch_lwip_end();
}
