// PicoDeck WiFi module: access-point (hotspot) mode.
//
// The hotspot is AP-only. Starting it leaves the saved station network and
// stopping it re-enables station mode; the launcher decides whether to
// reconnect afterwards.
#ifndef WIFI_AP_H
#define WIFI_AP_H

#include <stdbool.h>
#include <stdint.h>

// Returns true when the AP came up. ssid is 1..32 chars, pass is empty or
// 8..63 chars.
bool wifi_ap_start(const char *ssid, const char *pass, uint8_t channel);
void wifi_ap_stop(void);

bool        wifi_ap_active(void);
uint32_t    wifi_ap_state(void);       // 0 off, 1 starting, 2 up, 3 error
const char *wifi_ap_ip(void);
const char *wifi_ap_ssid(void);
int         wifi_ap_clients(void);

#endif
