#include <stdio.h>
#include <string.h>             // memset()
#include <time.h>               // time_t, struct tm, gmtime_r()
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/udp.h"           // lwIP's raw UDP API: udp_new, udp_sendto, udp_recv...

#include "ntp_client.h"
#include "dns_lookup.h"

#define NTP_SERVER        "pool.ntp.org"
#define NTP_PORT          123
#define NTP_PACKET_LEN    48
#define NTP_TIMEOUT_MS    3000          // UDP never retries by itself, so we give up after this
#define NTP_TO_UNIX_SECS  2208988800u   // seconds from 1 Jan 1900 (NTP) to 1 Jan 1970 (Unix)

typedef enum {
    NTP_IDLE,       // nothing in progress
    NTP_LOOKUP,     // waiting for DNS to find the server
    NTP_WAITING,    // question sent, waiting for the answer
    NTP_GOT_REPLY,  // an answer arrived
} ntp_job_t;

// Shared with the lwIP callback (background): main loop touches it only under the lwIP lock.
static ntp_job_t       job = NTP_IDLE;
static struct udp_pcb *pcb = NULL;
static uint8_t         reply[NTP_PACKET_LEN];
static uint64_t        t_send_us, t_recv_us;

// Our clock: at local time sync_us (microseconds since boot) it was unix_us_at_sync (microseconds since 1970).
static bool            clock_set = false;
static uint64_t        unix_us_at_sync;
static uint64_t        sync_us;

// Network byte order is big-endian: the most significant byte comes first.
static uint32_t read_be32(const uint8_t *b)
{
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
}

static uint64_t unix_now_us(void)
{
    return unix_us_at_sync + (time_us_64() - sync_us);
}

// Called by lwIP (in the background) when a UDP packet arrives on our port.
static void on_recv(void *arg, struct udp_pcb *upcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    if (job == NTP_WAITING && port == NTP_PORT && p->tot_len >= NTP_PACKET_LEN) {
        t_recv_us = time_us_64();
        pbuf_copy_partial(p, reply, NTP_PACKET_LEN, 0);
        job = NTP_GOT_REPLY;
    }
    pbuf_free(p);                   // always give the buffer back
}

// Call with the lwIP lock held.
static void close_socket(void)
{
    if (pcb != NULL) {
        udp_remove(pcb);
        pcb = NULL;
    }
}

// Called by the DNS module (from the main loop) once the server's address is known.
static void on_server_found(const char *name, const ip_addr_t *ip)
{
    if (ip == NULL) {
        printf("[ntp] cannot find '%s'\n", name);
        job = NTP_IDLE;
        return;
    }

    cyw43_arch_lwip_begin();
    pcb = udp_new_ip_type(IPADDR_TYPE_V4);
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, NTP_PACKET_LEN, PBUF_RAM);
    if (pcb == NULL || p == NULL) {
        printf("[ntp] out of memory\n");
        if (p != NULL) {
            pbuf_free(p);
        }
        close_socket();
        job = NTP_IDLE;
        cyw43_arch_lwip_end();
        return;
    }
    udp_recv(pcb, on_recv, NULL);

    // The question: 48 bytes, all zero except the first.
    // 0x1B = 00 011 011: leap indicator 0, version 3, mode 3 (client)
    uint8_t *q = (uint8_t *)p->payload;
    memset(q, 0, NTP_PACKET_LEN);
    q[0] = 0x1B;

    job = NTP_WAITING;
    t_send_us = time_us_64();
    err_t err = udp_sendto(pcb, p, ip, NTP_PORT);
    pbuf_free(p);                   // udp_sendto does not take ownership of the buffer
    if (err != ERR_OK) {
        printf("[ntp] send failed (%d)\n", err);
        close_socket();
        job = NTP_IDLE;
    } else {
        printf("[ntp] asking %s\n", ipaddr_ntoa(ip));
    }
    cyw43_arch_lwip_end();
}

void ntp_sync(void)
{
    if (job != NTP_IDLE) {
        printf("busy with the last request\n");
        return;
    }
    job = NTP_LOOKUP;
    if (!dns_lookup_start(NTP_SERVER, on_server_found)) {
        job = NTP_IDLE;
    }
}

void ntp_client_poll(void)
{
    cyw43_arch_lwip_begin();
    ntp_job_t result = job;
    bool timed_out = job == NTP_WAITING && time_us_64() - t_send_us > NTP_TIMEOUT_MS * 1000ull;
    if (result == NTP_GOT_REPLY || timed_out) {
        close_socket();
        job = NTP_IDLE;
    }
    cyw43_arch_lwip_end();

    if (timed_out) {
        printf("[ntp] no answer after %d ms (UDP packets can get lost: try again)\n", NTP_TIMEOUT_MS);
        return;
    }
    if (result != NTP_GOT_REPLY) {
        return;
    }

    uint8_t mode    = reply[0] & 0x07;          // lowest 3 bits: 4 = server
    uint8_t stratum = reply[1];                 // 1 = has its own atomic/GPS clock, 2 = asks a stratum 1...
    if (mode != 4 || stratum == 0) {            // stratum 0 = "kiss of death": the server refused us
        printf("[ntp] bad reply (mode %u, stratum %u)\n", mode, stratum);
        return;
    }

    // Transmit time stamp (bytes 40..47): when the server sent its answer.
    uint32_t secs = read_be32(&reply[40]);      // whole seconds since 1900
    uint32_t frac = read_be32(&reply[44]);      // fraction of a second, in units of 1/2^32 s
    uint64_t server_us = (uint64_t)(secs - NTP_TO_UNIX_SECS) * 1000000u
                       + (((uint64_t)frac * 1000000u) >> 32);

    // The answer spent about half the round trip travelling to us.
    uint64_t rtt_us = t_recv_us - t_send_us;
    uint64_t new_unix_us = server_us + rtt_us / 2;

    printf("[ntp] reply from a stratum %u server, round trip %.1f ms\n", stratum, rtt_us / 1000.0);

    // If the clock was already set, how far had it drifted?
    if (clock_set) {
        int64_t drift_us = (int64_t)(unix_us_at_sync + (t_recv_us - sync_us)) - (int64_t)new_unix_us;
        double since_s = (t_recv_us - sync_us) / 1e6;
        printf("[ntp] our clock was %+.1f ms off after %.0f s (%+.1f ppm)\n",
               drift_us / 1000.0, since_s, drift_us / since_s);
    }

    unix_us_at_sync = new_unix_us;
    sync_us = t_recv_us;
    clock_set = true;
    ntp_print_time();
}

void ntp_print_time(void)
{
    if (!clock_set) {
        printf("clock not set yet (type ntp)\n");
        return;
    }
    uint64_t now_us = unix_now_us();
    time_t secs = (time_t)(now_us / 1000000u);
    struct tm t;
    gmtime_r(&secs, &t);                        // seconds since 1970 -> year, month, day, hour...
    printf("%04d-%02d-%02d %02d:%02d:%02d.%03u UTC\n",
           t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec,
           (unsigned)((now_us / 1000u) % 1000u));
}
