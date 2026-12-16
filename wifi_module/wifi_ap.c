// ****************************************************************************
//
//              PicoDeck WiFi module - hotspot (SoftAP)
//
//   The access point is deliberately AP-only: the radio shares one channel
//   and AP+STA proved unstable on the Pico W with the rest of this module.
//   The launcher stops the hotspot and reconnects the saved station network
//   when the user leaves hotspot mode.
//
// ****************************************************************************

#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include "pico/cyw43_arch.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"

#include "dhcpserver.h"
#include "wifi_ap.h"

#define AP_IP   "192.168.4.1"

static bool        g_active;
static uint32_t    g_state;            // 0 off, 1 starting, 2 up, 3 error
static char        g_ssid[33];
static char        g_ip[16];
static dhcp_server_t g_dhcp;
static bool        g_dhcp_up;

bool wifi_ap_active(void) { return g_active; }
uint32_t wifi_ap_state(void) { return g_state; }

const char *wifi_ap_ip(void)
{
    if (!g_active) return "";
    const ip4_addr_t *ip = netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_AP]);
    if (ip && !ip4_addr_isany_val(*ip))
        snprintf(g_ip, sizeof(g_ip), "%s", ip4addr_ntoa(ip));
    else
        snprintf(g_ip, sizeof(g_ip), "%s", AP_IP);
    return g_ip;
}

const char *wifi_ap_ssid(void) { return g_ssid; }

int wifi_ap_clients(void)
{
    if (!g_active) return 0;
    int n = 0;
    cyw43_wifi_ap_get_stas(&cyw43_state, &n, NULL);
    if (n < 0) n = 0;
    return n;
}

bool wifi_ap_start(const char *ssid, const char *pass, uint8_t channel)
{
    if (g_active) return false;
    if (!ssid || !ssid[0] || strlen(ssid) > 32) return false;
    if (pass && pass[0] && (strlen(pass) < 8 || strlen(pass) > 63)) return false;
    if (channel == 0) channel = 3;
    if (channel < 1 || channel > 13) return false;

    g_state = 1;
    strncpy(g_ssid, ssid, sizeof(g_ssid) - 1);
    g_ssid[sizeof(g_ssid) - 1] = 0;
    g_ip[0] = 0;

    // AP-only: the station interface is torn down first (see file header).
    cyw43_arch_disable_sta_mode();
    cyw43_wifi_ap_set_channel(&cyw43_state, channel);
    cyw43_arch_enable_ap_mode(g_ssid, (pass && pass[0]) ? pass : NULL,
                              (pass && pass[0]) ? CYW43_AUTH_WPA2_AES_PSK
                                                : CYW43_AUTH_OPEN);

    ip4_addr_t gw, nm;
    IP4_ADDR(&gw, 192, 168, 4, 1);
    IP4_ADDR(&nm, 255, 255, 255, 0);
    dhcp_server_init(&g_dhcp, &cyw43_state.netif[CYW43_ITF_AP], &gw, &nm);
    g_dhcp_up = true;
    netif_set_hostname(&cyw43_state.netif[CYW43_ITF_AP], "picopad");

    g_active = true;
    g_state = 2;
    return true;
}

void wifi_ap_stop(void)
{
    if (!g_active && !g_dhcp_up) return;

    if (g_dhcp_up) {
        dhcp_server_deinit(&g_dhcp);
        g_dhcp_up = false;
    }
    cyw43_arch_disable_ap_mode();
    g_active = false;
    g_state = 0;
    g_ssid[0] = 0;
    g_ip[0] = 0;

    // Back to station mode. The caller decides whether to reconnect.
    cyw43_arch_enable_sta_mode();
}
