#include <stdio.h>
#include <string.h>
#include "pico/cyw43_arch.h"
#include "lwip/netif.h"

#include "access_point.h"
#include "dhcp_server.h"
#include "dns_server.h"
#include "wifi_credentials.h"

#if !defined(AP_SSID) || !defined(AP_PASSWORD)
#error "Add AP_SSID and AP_PASSWORD to config/wifi_credentials.h (see config/wifi_credentials.example.h)"
#endif

static bool ap_on = false;

void ap_start(void)
{
    if (ap_on) {
        printf("[ap] already on\n");
        return;
    }
    if (strlen(AP_PASSWORD) < 8) {
        printf("[ap] AP_PASSWORD must be at least 8 characters (WPA2 rule)\n");
        return;
    }
    cyw43_arch_enable_ap_mode(AP_SSID, AP_PASSWORD, CYW43_AUTH_WPA2_AES_PSK);

    // The driver gives the AP interface a fixed address (192.168.4.1/24).
    struct netif *netif = &cyw43_state.netif[CYW43_ITF_AP];
    dhcp_server_start(netif);
    dns_server_start(netif);        // every name -> the Pico, so phones open its page by themselves
    ap_on = true;
    printf("[ap] network '%s' is up; join it and open http://%s/\n",
           AP_SSID, ip4addr_ntoa(netif_ip4_addr(netif)));
}

void ap_stop(void)
{
    if (!ap_on) {
        printf("[ap] already off\n");
        return;
    }
    dns_server_stop();
    dhcp_server_stop();
    cyw43_arch_disable_ap_mode();
    ap_on = false;
    printf("[ap] network '%s' is off\n", AP_SSID);
}
