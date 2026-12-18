#include <stdio.h>
#include <string.h>             // memcpy(), memcmp(), memset()
#include <stddef.h>             // offsetof()
#include "pico/cyw43_arch.h"
#include "lwip/udp.h"
#include "lwip/netif.h"
#include "lwip/ip.h"            // ip_current_input_netif()

#include "dhcp_server.h"

#define DHCP_SERVER_PORT    67
#define DHCP_CLIENT_PORT    68
#define DHCP_FIRST_HOST     16          // clients get x.x.x.16, .17, ...
#define DHCP_MAX_CLIENTS    8
#define DHCP_LEASE_S        (24 * 3600) // how long a client may keep its address
#define DHCP_MIN_REPLY      300         // old BOOTP clients expect at least 300 bytes

// Message types (option 53)
#define DHCP_DISCOVER       1           // client: "is there a server?"
#define DHCP_OFFER          2           // server: "you can have this address"
#define DHCP_REQUEST        3           // client: "I'll take it"
#define DHCP_ACK            5           // server: "it's yours"
#define DHCP_NAK            6           // server: "no, start again"

// Option codes
#define OPT_PAD             0
#define OPT_SUBNET_MASK     1
#define OPT_ROUTER          3
#define OPT_DNS             6
#define OPT_REQUESTED_IP    50
#define OPT_LEASE_TIME      51
#define OPT_MSG_TYPE        53
#define OPT_SERVER_ID       54
#define OPT_END             255

// One DHCP message as it travels in the UDP packet. Only uint8_t fields: no padding is
// added between them and there is no byte-order question, so the struct matches the wire.
typedef struct {
    uint8_t op;             // 1 = from a client, 2 = from a server
    uint8_t htype;          // 1 = Ethernet-style addresses (WiFi uses them too)
    uint8_t hlen;           // 6 = MAC address length
    uint8_t hops;
    uint8_t xid[4];         // transaction id: the reply must carry the same value
    uint8_t secs[2];
    uint8_t flags[2];
    uint8_t ciaddr[4];      // client's current address, if it already has one
    uint8_t yiaddr[4];      // "your" address: the one the server gives
    uint8_t siaddr[4];
    uint8_t giaddr[4];
    uint8_t chaddr[16];     // client MAC address in the first 6 bytes
    uint8_t sname[64];
    uint8_t file[128];
    uint8_t magic[4];       // 99, 130, 83, 99: "options follow"
    uint8_t options[312];   // code, length, data, code, length, data, ..., 255
} dhcp_msg_t;

static const uint8_t MAGIC[4] = { 99, 130, 83, 99 };

typedef struct {
    bool    used;           // this address is offered or given to 'mac'
    bool    announce;       // the main loop should print it
    uint8_t mac[6];
} lease_t;

// Shared with the UDP callback (background): main loop touches it only under the lwIP lock.
static lease_t         leases[DHCP_MAX_CLIENTS];
static struct udp_pcb *pcb = NULL;
static struct netif   *ap_netif = NULL;
static int             table_full = 0;      // requests refused because all addresses are taken

// Find option 'code' in the options area. Returns a pointer to its data, or NULL if it is
// missing or shorter than 'min_len'.
static const uint8_t *find_option(const uint8_t *opt, size_t opt_len, uint8_t code, uint8_t min_len)
{
    size_t i = 0;
    while (i < opt_len && opt[i] != OPT_END) {
        if (opt[i] == OPT_PAD) {
            i++;
            continue;
        }
        if (i + 1 >= opt_len || i + 2 + opt[i + 1] > opt_len) {
            break;                              // option runs past the end: broken message
        }
        if (opt[i] == code) {
            return opt[i + 1] >= min_len ? &opt[i + 2] : NULL;
        }
        i += 2 + opt[i + 1];                    // skip code, length and data
    }
    return NULL;
}

// Write one option at p. Returns where the next one goes.
static uint8_t *put_option(uint8_t *p, uint8_t code, uint8_t len, const void *data)
{
    *p++ = code;
    *p++ = len;
    memcpy(p, data, len);
    return p + len;
}

// The slot for this MAC address: the one it already has, else a free one. -1 = table full.
static int lease_for(const uint8_t *mac)
{
    int free_slot = -1;
    for (int i = 0; i < DHCP_MAX_CLIENTS; i++) {
        if (leases[i].used && memcmp(leases[i].mac, mac, 6) == 0) {
            return i;
        }
        if (!leases[i].used && free_slot < 0) {
            free_slot = i;
        }
    }
    if (free_slot >= 0) {
        leases[free_slot].used = true;
        memcpy(leases[free_slot].mac, mac, 6);
    }
    return free_slot;
}

// Turn the request in 'm' into a reply of 'type' and broadcast it on the AP network.
static void send_reply(dhcp_msg_t *m, uint8_t type, const uint8_t *client_ip)
{
    uint8_t server_ip[4];
    memcpy(server_ip, &netif_ip4_addr(ap_netif)->addr, 4);     // stored in network byte order
    static const uint8_t mask[4] = { 255, 255, 255, 0 };
    const uint8_t lease[4] = { DHCP_LEASE_S >> 24, (DHCP_LEASE_S >> 16) & 0xFF,
                               (DHCP_LEASE_S >> 8) & 0xFF, DHCP_LEASE_S & 0xFF };  // big-endian

    m->op = 2;
    m->hops = 0;
    memset(m->secs, 0, sizeof m->secs);
    memset(m->ciaddr, 0, sizeof m->ciaddr);
    memcpy(m->yiaddr, client_ip, 4);
    memset(m->siaddr, 0, sizeof m->siaddr);
    memset(m->sname, 0, sizeof m->sname);
    memset(m->file, 0, sizeof m->file);
    memset(m->options, 0, sizeof m->options);

    uint8_t *o = m->options;
    o = put_option(o, OPT_MSG_TYPE, 1, &type);
    o = put_option(o, OPT_SERVER_ID, 4, server_ip);
    if (type != DHCP_NAK) {
        o = put_option(o, OPT_LEASE_TIME, 4, lease);
        o = put_option(o, OPT_SUBNET_MASK, 4, mask);
        o = put_option(o, OPT_ROUTER, 4, server_ip);
        o = put_option(o, OPT_DNS, 4, server_ip);
    }
    *o++ = OPT_END;

    size_t len = o - (uint8_t *)m;
    if (len < DHCP_MIN_REPLY) {
        len = DHCP_MIN_REPLY;                   // the rest is already zero
    }
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, len, PBUF_RAM);
    if (p == NULL) {
        return;
    }
    pbuf_take(p, m, len);
    // The client has no address yet, so it can only hear a broadcast.
    udp_sendto_if(pcb, p, IP_ADDR_BROADCAST, DHCP_CLIENT_PORT, ap_netif);
    pbuf_free(p);
}

// lwIP calls this (background) for every packet to port 67 on the AP network.
static void on_recv(void *arg, struct udp_pcb *upcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    static dhcp_msg_t m;                        // static: 552 bytes, too big for the stack
    memset(&m, 0, sizeof m);
    size_t len = pbuf_copy_partial(p, &m, sizeof m, 0);
    pbuf_free(p);

    size_t fixed = offsetof(dhcp_msg_t, options);   // 240 bytes before the options
    if (ip_current_input_netif() != ap_netif) {
        return;                                 // never answer on the home network
    }
    if (len < fixed || m.op != 1 || memcmp(m.magic, MAGIC, 4) != 0) {
        return;                                 // not a DHCP request
    }
    const uint8_t *type = find_option(m.options, len - fixed, OPT_MSG_TYPE, 1);
    if (type == NULL) {
        return;
    }

    int i = lease_for(m.chaddr);
    if (i < 0) {
        table_full++;
        return;
    }
    uint8_t client_ip[4];
    memcpy(client_ip, &netif_ip4_addr(ap_netif)->addr, 4);
    client_ip[3] = DHCP_FIRST_HOST + i;

    if (*type == DHCP_DISCOVER) {
        send_reply(&m, DHCP_OFFER, client_ip);
    } else if (*type == DHCP_REQUEST) {
        // The address it wants is in option 50, or in ciaddr when it renews.
        const uint8_t *want = find_option(m.options, len - fixed, OPT_REQUESTED_IP, 4);
        if (want == NULL) {
            want = m.ciaddr;
        }
        if (memcmp(want, client_ip, 4) == 0) {
            send_reply(&m, DHCP_ACK, client_ip);
            leases[i].announce = true;
        } else {
            static const uint8_t none[4] = { 0, 0, 0, 0 };
            send_reply(&m, DHCP_NAK, none);     // it asked for an address from another network
        }
    }
    // RELEASE, DECLINE, INFORM: ignored. The slot stays reserved for that MAC.
}

void dhcp_server_start(struct netif *netif)
{
    cyw43_arch_lwip_begin();
    if (pcb == NULL) {
        memset(leases, 0, sizeof leases);
        ap_netif = netif;
        pcb = udp_new();
        if (pcb != NULL) {
            udp_bind_netif(pcb, netif);         // only packets that arrive on the AP network
            udp_bind(pcb, IP_ANY_TYPE, DHCP_SERVER_PORT);
            udp_recv(pcb, on_recv, NULL);
        }
    }
    cyw43_arch_lwip_end();
    if (pcb == NULL) {
        printf("[dhcp] out of memory\n");
    }
}

void dhcp_server_stop(void)
{
    cyw43_arch_lwip_begin();
    if (pcb != NULL) {
        udp_remove(pcb);
        pcb = NULL;
    }
    cyw43_arch_lwip_end();
}

void dhcp_server_poll(void)
{
    for (int i = 0; i < DHCP_MAX_CLIENTS; i++) {
        uint8_t mac[6];
        bool show = false;

        cyw43_arch_lwip_begin();
        if (leases[i].announce) {
            leases[i].announce = false;
            memcpy(mac, leases[i].mac, 6);
            show = true;
        }
        cyw43_arch_lwip_end();

        if (show) {
            printf("[dhcp] gave 192.168.4.%d to %02x:%02x:%02x:%02x:%02x:%02x\n",
                   DHCP_FIRST_HOST + i, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        }
    }

    cyw43_arch_lwip_begin();
    int full = table_full;
    table_full = 0;
    cyw43_arch_lwip_end();
    if (full > 0) {
        printf("[dhcp] refused %d request(s): all %d addresses taken\n", full, DHCP_MAX_CLIENTS);
    }
}
