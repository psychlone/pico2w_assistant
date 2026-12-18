#include <stdio.h>
#include <string.h>             // memcmp(), memcpy()
#include <inttypes.h>           // PRId64
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/netif.h"         // netif_ip4_addr() etc.

#include "wifi.h"

// The WiFi name and password live in a file that git ignores.
#if __has_include("wifi_credentials.h")
#include "wifi_credentials.h"
#else
#error "Copy wifi_credentials.example.h to wifi_credentials.h and put your WiFi name and password in it"
#endif

#define WIFI_COUNTRY        CYW43_COUNTRY_UK   // allowed channels: 1..13
#define WIFI_CONNECT_MS     30000              // give up joining after this long
#define WIFI_MAX_NETWORKS   20                 // rows in the scan table

// ---------------------------------------------------------------------------
// Start-up
// ---------------------------------------------------------------------------
bool wifi_init(void)
{
    if (cyw43_arch_init_with_country(WIFI_COUNTRY) != 0) {
        return false;
    }
    cyw43_arch_enable_sta_mode();   // station = client, like a phone or laptop
    return true;
}

// ---------------------------------------------------------------------------
// Scan
// ---------------------------------------------------------------------------
typedef struct {
    char     ssid[33];      // network name: up to 32 characters + '\0'
    uint8_t  bssid[6];      // the access point's MAC address (unique per radio)
    int16_t  rssi;          // signal strength in dBm (closer to 0 = stronger)
    uint16_t channel;       // 2.4 GHz channel 1..13
    uint8_t  auth;          // security bits from the driver: 0 = open
} network_t;

static network_t networks[WIFI_MAX_NETWORKS];
static int network_count = 0;

// Called by the driver (in the background) for every answer it hears during a scan.
// The same access point is usually heard several times, so keep one row per BSSID.
static int scan_callback(void *env, const cyw43_ev_scan_result_t *result)
{
    if (result == NULL) {
        return 0;
    }

    for (int i = 0; i < network_count; i++) {
        if (memcmp(networks[i].bssid, result->bssid, 6) == 0) {   // already in the table?
            if (result->rssi > networks[i].rssi) {
                networks[i].rssi = result->rssi;                  // keep the strongest reading
            }
            return 0;
        }
    }

    if (network_count < WIFI_MAX_NETWORKS) {
        network_t *n = &networks[network_count];                  // the next free row
        int len = result->ssid_len > 32 ? 32 : result->ssid_len;  // never trust a length from the air
        memcpy(n->ssid, result->ssid, len);                       // the SSID is not '\0'-terminated,
        n->ssid[len] = '\0';                                      // so add the end marker ourselves
        memcpy(n->bssid, result->bssid, 6);
        n->rssi    = result->rssi;
        n->channel = result->channel;
        n->auth    = result->auth_mode;
        network_count++;
    }
    return 0;
}

static const char *auth_name(uint8_t auth)
{
    if (auth == 0) return "open";
    if (auth & 4)  return "WPA2/3";   // bit 2: RSN element (WPA2 or WPA3)
    if (auth & 2)  return "WPA";      // bit 1: WPA element
    return "WEP";                     // bit 0 only: privacy flag
}

void wifi_scan(void)
{
    network_count = 0;
    cyw43_wifi_scan_options_t options = {0};   // all zero = default scan

    absolute_time_t t0 = get_absolute_time();
    int err = cyw43_wifi_scan(&cyw43_state, &options, NULL, scan_callback);
    if (err != 0) {
        printf("scan could not start (error %d)\n", err);
        return;
    }
    printf("scanning...\n");

    while (cyw43_wifi_scan_active(&cyw43_state)) {   // the chip does the work; we just wait
        sleep_ms(10);
    }
    int64_t took_ms = absolute_time_diff_us(t0, get_absolute_time()) / 1000;

    printf("found %d network(s) in %" PRId64 " ms\n", network_count, took_ms);
    printf("  RSSI  CH  SECURITY  BSSID              SSID\n");
    for (int i = 0; i < network_count; i++) {
        network_t *n = &networks[i];
        printf("  %4d  %2u  %-8s  %02x:%02x:%02x:%02x:%02x:%02x  %s\n",
               n->rssi, n->channel, auth_name(n->auth),
               n->bssid[0], n->bssid[1], n->bssid[2], n->bssid[3], n->bssid[4], n->bssid[5],
               n->ssid[0] ? n->ssid : "(hidden)");
    }
}

// ---------------------------------------------------------------------------
// Connect / disconnect / info
// ---------------------------------------------------------------------------
static const char *link_name(int status)
{
    switch (status) {
    case CYW43_LINK_DOWN:    return "down";
    case CYW43_LINK_JOIN:    return "joining (finding the AP, checking the password)";
    case CYW43_LINK_NOIP:    return "joined, waiting for DHCP to give us an IP";
    case CYW43_LINK_UP:      return "UP (has an IP address)";
    case CYW43_LINK_FAIL:    return "failed";
    case CYW43_LINK_NONET:   return "network not found";
    case CYW43_LINK_BADAUTH: return "wrong password";
    default:                 return "?";
    }
}

static void print_ip(void)
{
    struct netif *n = &cyw43_state.netif[CYW43_ITF_STA];   // lwIP's record of our WiFi interface
    cyw43_arch_lwip_begin();                               // lock: lwIP also runs in the background
    // ip4addr_ntoa() reuses one buffer, so one call per printf
    printf("IP %s", ip4addr_ntoa(netif_ip4_addr(n)));
    printf("  mask %s", ip4addr_ntoa(netif_ip4_netmask(n)));
    printf("  gateway %s\n", ip4addr_ntoa(netif_ip4_gw(n)));
    cyw43_arch_lwip_end();
}

void wifi_connect(void)
{
    printf("connecting to '%s'...\n", WIFI_SSID);           // never print the password
    absolute_time_t t0 = get_absolute_time();

    // Start joining and return at once; the chip and lwIP do the work in the background.
    // WPA3_WPA2 works with WPA2 routers and with WPA2/WPA3 "transition mode" routers.
    int err = cyw43_arch_wifi_connect_async(WIFI_SSID, WIFI_PASSWORD, CYW43_AUTH_WPA3_WPA2_AES_PSK);
    if (err != 0) {
        printf("could not start (error %d)\n", err);
        return;
    }

    // Print each status change with a time stamp.
    absolute_time_t deadline = make_timeout_time_ms(WIFI_CONNECT_MS);
    int last = 99;                                          // not a real status: forces the first print
    while (!time_reached(deadline)) {
        int status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
        if (status != last) {
            int64_t ms = absolute_time_diff_us(t0, get_absolute_time()) / 1000;
            printf("  %5" PRId64 " ms  status %2d: %s\n", ms, status, link_name(status));
            last = status;
        }
        if (status == CYW43_LINK_UP || status < 0) {        // finished: success or a failure code
            break;
        }
        sleep_ms(10);
    }

    if (last == CYW43_LINK_UP) {
        print_ip();
    } else if (last >= 0) {
        printf("gave up after %d s\n", WIFI_CONNECT_MS / 1000);
    }
}

void wifi_disconnect(void)
{
    cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
    printf("left the network\n");
}

void wifi_info(void)
{
    uint8_t mac[6];
    cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_STA, mac);
    int status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    printf("our MAC %02x:%02x:%02x:%02x:%02x:%02x, status %d: %s\n",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], status, link_name(status));
    if (status == CYW43_LINK_UP) {
        print_ip();
    }
}
