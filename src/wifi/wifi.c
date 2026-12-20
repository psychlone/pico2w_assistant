#include <stdio.h>
#include <string.h>             // memcmp(), memcpy()
#include <inttypes.h>           // PRId64, PRIu32
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/netif.h"         // netif_ip4_addr() etc.

#include "wifi.h"
#include "settings.h"           // the home network's name and password
#define WIFI_COUNTRY        CYW43_COUNTRY_UK   // allowed channels: 1..13
#define WIFI_CONNECT_MS     30000              // give up joining after this long
#define WIFI_MAX_NETWORKS   20                 // rows in the scan table
#define WIFI_RETRY_MIN_MS   1000               // first wait after a failed try
#define WIFI_RETRY_MAX_MS   30000              // longest wait between tries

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
// Connection state machine
// ---------------------------------------------------------------------------
typedef enum {
    WIFI_IDLE,          // not connected, not trying
    WIFI_CONNECTING,    // join + DHCP in progress
    WIFI_UP,            // connected with an IP address
    WIFI_WAIT_RETRY,    // a try failed or the link was lost; waiting before the next try
} wifi_state_t;

static wifi_state_t state = WIFI_IDLE;
static absolute_time_t state_deadline;         // when CONNECTING gives up / WAIT_RETRY ends
static absolute_time_t connect_started;        // for the time stamps
static int last_status = 99;                   // last link status printed (99 = none yet)
static uint32_t retry_ms = WIFI_RETRY_MIN_MS;  // current wait between tries (doubles each failure)

static const char *state_name(wifi_state_t s)
{
    switch (s) {
    case WIFI_IDLE:       return "idle";
    case WIFI_CONNECTING: return "connecting";
    case WIFI_UP:         return "up";
    case WIFI_WAIT_RETRY: return "waiting to retry";
    default:              return "?";
    }
}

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

static void enter_state(wifi_state_t new_state)
{
    printf("[wifi] %s -> %s\n", state_name(state), state_name(new_state));
    state = new_state;
}

// Start one connection attempt (non-blocking).
static void begin_connect(void)
{
    const settings_t *s = settings_get();
    enter_state(WIFI_CONNECTING);
    printf("[wifi] connecting to '%s'\n", s->wifi_ssid);    // never print the password
    connect_started = get_absolute_time();
    state_deadline  = make_timeout_time_ms(WIFI_CONNECT_MS);
    last_status     = 99;
    // WPA3_WPA2 works with WPA2 routers and with WPA2/WPA3 "transition mode" routers.
    int err = cyw43_arch_wifi_connect_async(s->wifi_ssid, s->wifi_password, CYW43_AUTH_WPA3_WPA2_AES_PSK);
    if (err != 0) {
        printf("[wifi] could not start (error %d)\n", err);
    }
}

// A try failed or the link was lost: wait, then try again. Each failure doubles the wait.
static void schedule_retry(void)
{
    enter_state(WIFI_WAIT_RETRY);
    cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);          // clean slate for the next try
    printf("[wifi] next try in %" PRIu32 " ms\n", retry_ms);
    state_deadline = make_timeout_time_ms(retry_ms);
    retry_ms *= 2;
    if (retry_ms > WIFI_RETRY_MAX_MS) {
        retry_ms = WIFI_RETRY_MAX_MS;
    }
}

void wifi_poll(void)
{
    int status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);

    switch (state) {
    case WIFI_IDLE:
        break;                                              // nothing to do

    case WIFI_CONNECTING:
        if (status != last_status) {                        // print each step with a time stamp
            int64_t ms = absolute_time_diff_us(connect_started, get_absolute_time()) / 1000;
            printf("[wifi] %5" PRId64 " ms  status %2d: %s\n", ms, status, link_name(status));
            last_status = status;
        }
        if (status == CYW43_LINK_UP) {
            print_ip();
            retry_ms = WIFI_RETRY_MIN_MS;                   // success: reset the back-off
            enter_state(WIFI_UP);
        } else if (status < 0) {                            // NONET, BADAUTH or FAIL
            schedule_retry();
        } else if (time_reached(state_deadline)) {
            printf("[wifi] no IP after %d s\n", WIFI_CONNECT_MS / 1000);
            schedule_retry();
        }
        break;

    case WIFI_UP:
        if (status != CYW43_LINK_UP) {
            printf("[wifi] link lost (status %d: %s)\n", status, link_name(status));
            schedule_retry();
        }
        break;

    case WIFI_WAIT_RETRY:
        if (time_reached(state_deadline)) {
            begin_connect();
        }
        break;
    }
}

void wifi_start(void)
{
    retry_ms = WIFI_RETRY_MIN_MS;
    if (settings_get()->wifi_ssid[0] == '\0') {
        printf("[wifi] no home network saved: set one up from the Pico's own network\n");
    } else if (state == WIFI_IDLE) {
        begin_connect();
    } else {
        printf("[wifi] already %s\n", state_name(state));
    }
}

void wifi_stop(void)
{
    cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
    enter_state(WIFI_IDLE);
}

void wifi_drop(void)
{
    // Break the link but stay in our current state, as if the router had gone away.
    cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
    printf("[wifi] link dropped on purpose\n");
}

bool wifi_is_up(void)
{
    return state == WIFI_UP;
}

void wifi_power_save(bool on)
{
    // CYW43_PERFORMANCE_PM is the driver's default: the radio dozes 200 ms after the last traffic.
    int err = cyw43_wifi_pm(&cyw43_state, on ? CYW43_PERFORMANCE_PM : CYW43_NONE_PM);
    printf("power save %s%s\n", on ? "ON" : "OFF", err ? " (failed)" : "");
}

void wifi_info(void)
{
    uint8_t mac[6];
    cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_STA, mac);
    int status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    printf("our MAC %02x:%02x:%02x:%02x:%02x:%02x\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    printf("state %s, link status %d: %s\n", state_name(state), status, link_name(status));
    if (status == CYW43_LINK_UP) {
        print_ip();
    }
}
