#include <stdio.h>
#include <string.h>
#include "pico/cyw43_arch.h"
#include "lwip/udp.h"
#include "lwip/netif.h"
#include "lwip/ip.h"            // ip_current_input_netif()

#include "dns_server.h"

#define DNS_PORT        53
#define DNS_MSG_MAX     512         // classic DNS over UDP never exceeds 512 bytes
#define DNS_HEADER_LEN  12
#define DNS_TTL_S       10          // short: phones should forget these answers after leaving
#define DNS_NAME_MAX    64          // longest name we keep for the log
#define DNS_LOG_SIZE    8           // names waiting to be printed

#define DNS_TYPE_A      1           // "IPv4 address, please"
#define DNS_CLASS_IN    1           // "Internet" class (the only one in use)

// Ring buffer of names for the main loop to print. The callback writes at 'head',
// the main loop reads at 'tail'; when it is full, new names are only counted.
static char names[DNS_LOG_SIZE][DNS_NAME_MAX];
static int  head = 0, tail = 0, dropped = 0;

// Shared with the UDP callback (background): main loop touches it only under the lwIP lock.
static struct udp_pcb *pcb = NULL;
static struct netif   *ap_netif = NULL;

// Big-endian 16-bit number at p (network byte order).
static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

// Walk the question name (e.g. 7 "example" 3 "com" 0) starting at offset 'pos'.
// Writes it as text ("example.com") into 'out'. Returns the offset just after the name,
// or 0 if the name is broken or runs past 'len'.
static size_t read_name(const uint8_t *msg, size_t len, size_t pos, char *out, size_t out_size)
{
    size_t o = 0;
    while (pos < len) {
        uint8_t label = msg[pos++];
        if (label == 0) {
            out[o] = '\0';
            return pos;
        }
        if (label > 63 || pos + label > len) {
            return 0;                       // compressed or broken: not used in questions
        }
        if (o > 0 && o < out_size - 1) {
            out[o++] = '.';                 // a dot before every label except the first
        }
        for (int i = 0; i < label; i++) {
            if (o < out_size - 1) {
                out[o++] = (char)msg[pos + i];
            }
        }
        pos += label;
    }
    return 0;
}

// lwIP calls this (background) for every packet to port 53 on the AP network.
static void on_recv(void *arg, struct udp_pcb *upcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    static uint8_t msg[DNS_MSG_MAX];
    size_t len = pbuf_copy_partial(p, msg, sizeof msg, 0);
    pbuf_free(p);

    if (ip_current_input_netif() != ap_netif) {
        return;                             // never answer on the home network
    }
    // Header: id(2) flags(2) questions(2) answers(2) authority(2) additional(2)
    if (len < DNS_HEADER_LEN || (msg[2] & 0x80) != 0 || read_be16(&msg[4]) != 1) {
        return;                             // too short, a reply, or not exactly one question
    }
    char name[DNS_NAME_MAX];
    size_t end = read_name(msg, len, DNS_HEADER_LEN, name, sizeof name);
    if (end == 0 || end + 4 > len) {
        return;
    }
    uint16_t qtype  = read_be16(&msg[end]);
    uint16_t qclass = read_be16(&msg[end + 2]);
    end += 4;                               // the reply keeps the question up to here

    // Remember the name for the main loop (if there is room).
    int next = (head + 1) % DNS_LOG_SIZE;
    if (next != tail) {
        strcpy(names[head], name);
        head = next;
    } else {
        dropped++;
    }

    // Turn the question into an answer, in place.
    // The answer adds 16 bytes after the question; it must still fit in msg[].
    bool answer = (qtype == DNS_TYPE_A && qclass == DNS_CLASS_IN && end + 16 <= sizeof msg);
    msg[2] = 0x84 | (msg[2] & 0x01);        // reply + authoritative, keep "recursion desired"
    msg[3] = 0x00;                          // no error
    msg[6] = 0;                             // answer count
    msg[7] = answer ? 1 : 0;
    memset(&msg[8], 0, 4);                  // no authority or additional records
    size_t out = end;

    if (answer) {
        // 0xC00C = "the name at offset 12", i.e. the name in the question (compression)
        const uint8_t record[] = { 0xC0, 0x0C, 0, DNS_TYPE_A, 0, DNS_CLASS_IN,
                                   0, 0, 0, DNS_TTL_S, 0, 4 };
        memcpy(&msg[out], record, sizeof record);
        out += sizeof record;
        memcpy(&msg[out], &netif_ip4_addr(ap_netif)->addr, 4);     // the Pico's address
        out += 4;
    }
    // Other types (e.g. AAAA for IPv6) get "no error, no answer": the phone then uses IPv4.

    struct pbuf *r = pbuf_alloc(PBUF_TRANSPORT, out, PBUF_RAM);
    if (r == NULL) {
        return;
    }
    pbuf_take(r, msg, out);
    udp_sendto_if(upcb, r, addr, port, ap_netif);       // back to whoever asked
    pbuf_free(r);
}

void dns_server_start(struct netif *netif)
{
    cyw43_arch_lwip_begin();
    if (pcb == NULL) {
        head = tail = dropped = 0;
        ap_netif = netif;
        pcb = udp_new();
        if (pcb != NULL) {
            udp_bind_netif(pcb, netif);     // only packets that arrive on the AP network
            udp_bind(pcb, IP_ANY_TYPE, DNS_PORT);
            udp_recv(pcb, on_recv, NULL);
        }
    }
    cyw43_arch_lwip_end();
    if (pcb == NULL) {
        printf("[dns] out of memory\n");
    }
}

void dns_server_stop(void)
{
    cyw43_arch_lwip_begin();
    if (pcb != NULL) {
        udp_remove(pcb);
        pcb = NULL;
    }
    cyw43_arch_lwip_end();
}

void dns_server_poll(void)
{
    while (true) {
        char name[DNS_NAME_MAX];
        bool have = false;

        cyw43_arch_lwip_begin();
        if (tail != head) {
            strcpy(name, names[tail]);
            tail = (tail + 1) % DNS_LOG_SIZE;
            have = true;
        }
        cyw43_arch_lwip_end();

        if (!have) {
            break;
        }
        printf("[dns] %s -> Pico\n", name);
    }

    cyw43_arch_lwip_begin();
    int lost = dropped;
    dropped = 0;
    cyw43_arch_lwip_end();
    if (lost > 0) {
        printf("[dns] (%d more not shown)\n", lost);
    }
}
