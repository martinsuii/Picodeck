// PicoDeck WiFi module: native port-80 HTTP + WebSocket server.
//
// It serves the status page/API when idle. An app can switch it into game-host
// mode: serve its own page from flash and broadcast JSON snapshots to up to
// three WebSocket player slots. The AP is the native hotspot (wifi_ap.c).
#ifndef WIFI_WEB_H
#define WIFI_WEB_H

#include <stdbool.h>
#include <stdint.h>

#include "wifi_shared.h"

// Native status server. wifi_web_start() is called once at module boot.
void wifi_web_start(void);
void wifi_web_stop(void);
void wifi_web_poll(void);

bool wifi_web_active(void);
int  wifi_web_clients(void);   // WebSocket clients (status or game)

// --- game host ------------------------------------------------------------

// App-owned memory, configured before wifi_web_host_start().
void wifi_web_host_set_html(uint32_t addr, uint32_t len);
void wifi_web_host_set_snapshot(uint32_t addr, uint32_t stride, uint32_t max);
void wifi_web_host_set_conns(uint32_t addr, uint32_t bytes);

// Switch the server into game mode. Starts the native hotspot with
// ssid/pass only if no hotspot is already up. Returns 0 or a negative error.
int  wifi_web_host_start(const char *ssid, const char *pass);

// Leave game mode, close game sockets and resume the status page. Stops the
// hotspot only if this host started it.
void wifi_web_host_stop(void);

bool        wifi_web_host_active(void);
const char *wifi_web_host_ip(void);
const char *wifi_web_host_ssid(void);

// Close a game WebSocket slot and ban its IP for 60 seconds.
void wifi_web_host_kick(int slot);

#endif
