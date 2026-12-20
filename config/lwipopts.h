// lwipopts.h: settings for lwIP, the TCP/IP network stack.
// lwIP reads this file at compile time. Anything not set here keeps lwIP's default (lwip/opt.h).
#ifndef LWIPOPTS_H
#define LWIPOPTS_H

// --- How lwIP runs ---
#define NO_SYS                      1     // no operating system: the cyw43_arch background runs lwIP
#define LWIP_SOCKET                 0     // no BSD socket API (needs an OS)
#define LWIP_NETCONN                0     // no netconn API (needs an OS)
#define MEM_LIBC_MALLOC             0     // lwIP uses its own fixed memory pool, not malloc()
                                          // (malloc is not safe from the background interrupt)

// --- Memory ---
#define MEM_ALIGNMENT               4     // 32-bit CPU: keep buffers on 4-byte boundaries
#define MEM_SIZE                    16000 // bytes in lwIP's general memory pool; holds all data being
                                          // sent until it is acknowledged. Each TCP segment takes
                                          // ~1.5 KB here, so 4 web answers of 2 segments need ~12 KB.
#define PBUF_POOL_SIZE              24    // number of packet buffers (pbufs) for received data
#define MEMP_NUM_TCP_SEG            32    // TCP segments that can be queued at once
#define MEMP_NUM_ARP_QUEUE          10    // packets waiting for an ARP answer

// --- Protocols ---
#define LWIP_IPV4                   1
#define LWIP_ARP                    1     // find MAC addresses of IP addresses on the local network
#define LWIP_ETHERNET               1     // WiFi frames look like Ethernet frames to lwIP
#define LWIP_ICMP                   1     // answer "ping"
#define LWIP_RAW                    1     // lwIP's callback ("raw") API
#define LWIP_DHCP                   1     // ask the router for an IP address automatically
#define LWIP_DNS                    1     // turn names like "example.com" into IP addresses
#define LWIP_UDP                    1
#define LWIP_TCP                    1
#define TCP_MSS                     1460  // biggest TCP payload in one packet (Ethernet 1500 - headers)
#define TCP_WND                     (8 * TCP_MSS)
#define TCP_SND_BUF                 (8 * TCP_MSS)
#define TCP_SND_QUEUELEN            ((4 * (TCP_SND_BUF) + (TCP_MSS - 1)) / (TCP_MSS))
#define LWIP_TCP_KEEPALIVE          1

// --- DHCP speed-ups ---
#define DHCP_DOES_ARP_CHECK         0     // don't spend ~2 s checking the offered address is free
#define LWIP_DHCP_DOES_ACD_CHECK    0     // same check, newer lwIP name

// --- Network interface ---
#define LWIP_NETIF_HOSTNAME         1     // send a host name to the router (shows in its device list)
#define LWIP_NETIF_STATUS_CALLBACK  1
#define LWIP_NETIF_LINK_CALLBACK    1
#define LWIP_NETIF_TX_SINGLE_PBUF   1     // the CYW43 driver wants each outgoing packet in one piece
#define LWIP_CHKSUM_ALGORITHM       3     // fastest checksum routine

// --- Statistics / debug output: off ---
#define LWIP_STATS                  0
#define LWIP_DEBUG                  0

#endif
