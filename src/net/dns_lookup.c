#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/dns.h"           // lwIP's DNS client: dns_gethostbyname(), dns_getserver()

#include "dns_lookup.h"
#include "wifi.h"

#define DNS_NAME_MAX  63        // longest name we accept

typedef enum {
    DNS_IDLE,       // nothing in progress
    DNS_BUSY,       // waiting for the DNS server's answer
    DNS_DONE,       // finished: found or not found
} dns_job_t;

// Shared with the lwIP callback (background): main loop touches it only under the lwIP lock.
static dns_job_t          job = DNS_IDLE;
static bool               found;
static bool               instant;          // answered without asking the network
static ip_addr_t          result;
static char               name[DNS_NAME_MAX + 1];
static dns_lookup_done_fn done_fn;
static uint64_t           t_start_us, t_end_us;

// lwIP calls this (in the background) when the DNS server answers or gives up.
static void on_found(const char *hostname, const ip_addr_t *ip, void *arg)
{
    if (ip != NULL) {
        result = *ip;           // copy the address: the pointer is only valid during this call
        found = true;
    } else {
        found = false;
    }
    t_end_us = time_us_64();
    job = DNS_DONE;
}

bool dns_lookup_start(const char *text, dns_lookup_done_fn done)
{
    if (!wifi_is_up()) {
        printf("WiFi is not connected\n");
        return false;
    }
    if (strlen(text) > DNS_NAME_MAX) {
        printf("name too long (max %d characters)\n", DNS_NAME_MAX);
        return false;
    }

    cyw43_arch_lwip_begin();
    if (job != DNS_IDLE) {
        printf("busy with the last lookup\n");
        cyw43_arch_lwip_end();
        return false;
    }

    strcpy(name, text);         // safe: the length was checked above
    done_fn = done;
    t_start_us = time_us_64();

    err_t err = dns_gethostbyname(name, &result, on_found, NULL);
    if (err == ERR_OK) {                    // a plain IP address, or a name still in the cache
        found = true;
        instant = true;
        t_end_us = t_start_us;
        job = DNS_DONE;
    } else if (err == ERR_INPROGRESS) {     // a question has been sent; on_found() will be called
        instant = false;
        job = DNS_BUSY;
        printf("[dns] asking %s for '%s'\n", ipaddr_ntoa(dns_getserver(0)), name);
    } else {
        printf("[dns] could not start the lookup (%d)\n", err);
    }
    cyw43_arch_lwip_end();

    return err == ERR_OK || err == ERR_INPROGRESS;
}

void dns_lookup_poll(void)
{
    // Copy the result out under the lock, then print and call done_fn without holding it.
    cyw43_arch_lwip_begin();
    if (job != DNS_DONE) {
        cyw43_arch_lwip_end();
        return;
    }
    bool ok = found;
    ip_addr_t ip = result;
    dns_lookup_done_fn fn = done_fn;
    uint32_t took_ms = (uint32_t)((t_end_us - t_start_us) / 1000);
    bool was_instant = instant;
    job = DNS_IDLE;
    cyw43_arch_lwip_end();

    if (ok) {
        printf("[dns] %s -> %s", name, ipaddr_ntoa(&ip));
        if (was_instant) {
            printf(" (instant: IP address or cached)\n");
        } else {
            printf(" in %lu ms\n", (unsigned long)took_ms);
        }
    } else {
        printf("[dns] '%s' not found (after %lu ms)\n", name, (unsigned long)took_ms);
    }

    if (fn != NULL) {
        fn(name, ok ? &ip : NULL);  // ok ? a : b  = "if ok then a else b"
    }
}
