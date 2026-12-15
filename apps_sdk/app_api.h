// ****************************************************************************
//
//                    PicoPad custom app API (v1)
//
//   Apps are ordinary PicoLibSDK programs (display, keys, SD, sound) plus the
//   functions below. They run while the native WiFi module keeps running on
//   core 1, so the API talks to it through the shared page.
//
// ****************************************************************************

#ifndef _APP_API_H
#define _APP_API_H

#include <stdint.h>
#include "../app_shared.h"
#include "../wifi_module/wifi_shared.h"

#define APP_API_VERSION_STR  "1"

typedef struct {
    char ssid[33];
    int  rssi;
} AppWifiNet;

// --- app entry -------------------------------------------------------------
// Define this in your app. Returning from it exits to the launcher.
void AppMain(void);

// --- system ----------------------------------------------------------------
void AppExit(void)     __attribute__((noreturn));
void AppReboot(void)   __attribute__((noreturn));
void AppRecovery(void);
void AppBootsel(void);

// Themed crash screen. code is shown in the corner. Never returns.
void AppBsod(const char* title, const char* line1,
             const char* line2, uint32_t code) __attribute__((noreturn));

int         AppBatteryMv(void);     // last value published by the launcher
const char* AppId(void);
uint32_t    AppApiVersion(void);

// File path passed by "Open with app" (empty string if none).
const char* AppArgPath(void);

// Active launcher theme colours. idx is APP_TH_*; returns a sensible default
// when the launcher did not provide a palette.
uint16_t    AppTheme(int idx);
const char* AppThemeName(void);
// Palette handoff version/count published by the launcher (1/11 on old
// launchers, 2/20 with the extended tokens). Use to degrade cleanly.
uint32_t    AppThemeVersion(void);
int         AppThemeCount(void);

// --- per-app config and data (/apps/<id>/...) ------------------------------
// Returns length on success, -1 on error.
int AppConfigRead(const char* key, char* out, int max);
// Returns 0 on success, -1 on error.
int AppConfigWrite(const char* key, const char* value);
const char* AppDataPath(void);

// --- permissions -----------------------------------------------------------
// Some API calls ask the user before they run. The grant is remembered per
// app in config.ini unless the user picks "once". This is consent UI, not a
// sandbox: apps are ordinary PicoLibSDK programs and can bypass these
// wrappers (see README).
#define APP_PERM_NETWORK   (1u << 0)   // AppHttpGet / AppNetOpen
#define APP_PERM_FLASH     (1u << 1)   // AppFlashErase / AppFlashWrite
#define APP_PERM_USB       (1u << 2)   // AppUsbInit
#define APP_PERM_BOOTSEL   (1u << 3)   // AppBootsel
#define APP_PERM_RECOVERY  (1u << 4)   // AppRecovery

// Returns 1 if every bit in perms is granted, 0 if the user denied it.
// Prompts on first use unless already granted.
int  AppPermission(uint32_t perms, const char* reason);
int  AppHasPermission(uint32_t perms);

// --- USB device ------------------------------------------------------------
// Require APP_PERM_USB. Takes over the USB port; class drivers are selected
// by defining USE_USB_DEV_* before #include "include.h" in the app.
int  AppUsbInit(const sUsbDevSetupDesc* desc);

// --- flash (game/WiFi area only) ------------------------------------------
// Require APP_PERM_FLASH. Addresses are absolute XIP addresses in
// [0x10000100, 0x100A0000). Erase: 4 KB aligned. Write: 256-byte aligned
// and a multiple of 256 bytes; data must be in RAM. Core 1 is parked for the
// operation, so the WiFi module pauses and resumes around it.
// Returns 0 on success, negative on error/denial.
int  AppFlashErase(uint32_t addr, uint32_t size);
int  AppFlashWrite(uint32_t addr, const void* data, uint32_t size);

// --- WiFi (native module on core 1) ----------------------------------------
int         AppWifiPresent(void);   // module installed in flash
int         AppWifiReady(void);     // module running + radio up
int         AppWifiLinkUp(void);
const char* AppWifiIp(void);
int         AppWifiRssi(void);
const char* AppWifiSsid(void);

int  AppWifiScan(AppWifiNet* out, int max, uint32_t timeout_ms);
void AppWifiConnect(const char* ssid, const char* pass);
void AppWifiDisconnect(void);

// HTTP GET. http:// goes direct; https:// uses the installed SD proxy when
// active (otherwise returns an error). Returns body length (headers included)
// or a negative error. Do not use HTTP and raw sockets at the same time: they
// share the same 4 KB network scratch area.
int AppHttpGet(const char* url, char* out, int max);

// HTTPS proxy configured by the launcher from /Conf/PROXY.CFG.
int         AppProxyActive(void);
const char* AppProxyHost(void);
int         AppProxyPort(void);
const char* AppProxyToken(void);

// --- hotspot (module >= 1.4.0) --------------------------------------------
// Starts the module's SoftAP. The hotspot is AP-only: the station link is
// dropped until AppHotspotStop() is called. Requires APP_PERM_NETWORK.
// ssid is 1..32 chars; pass is empty (open) or 8..63 chars.
// Returns 0 when the request was queued, negative on error.
int  AppHotspotStart(const char* ssid, const char* pass);
void AppHotspotStop(void);
int  AppHotspotState(void);      // 0 off, 1 starting, 2 up, 3 error
int  AppHotspotClients(void);    // associated stations
const char* AppHotspotIp(void);  // "192.168.4.1" while up, else ""
const char* AppHotspotSsid(void);

// --- raw TCP (module >= 1.2.18) -------------------------------------------
// 2 stop-and-wait sockets, 1 KB RX + 1 KB TX each.
// AppNetOpen returns 0/1, or -1 when no socket is free / unsupported.
int  AppNetFeatures(void);
int  AppNetOpen(const char* host, int port);
int  AppNetState(int sock);              // 0 idle,1 dns,2 connecting,3 open,4 closed,5 error
int  AppNetSend(int sock, const void* data, int len);   // 0 ok, negative error
int  AppNetRecv(int sock, void* buf, int max);          // bytes, 0 none, negative error
void AppNetClose(int sock);

// --- UI helpers ------------------------------------------------------------
// Show a brief themed toast. Blocks for duration_ms (0 = ~1.6 s, max 5 s).
// The app should redraw its screen afterwards.
void AppToast(const char* text, uint32_t duration_ms);

// File dialog on the SD card.
// mode: APP_FILE_OPEN selects an existing file; APP_FILE_SAVE chooses a
// folder and appends suggested_name (no file is created).
// ext: optional 1-3 char extension filter (e.g. "BMP", NULL for any).
// Returns 1 on success, 0 on cancel, negative on error.
#define APP_FILE_OPEN 0
#define APP_FILE_SAVE 1
int AppFilePicker(const char* start_dir, const char* ext, int mode,
                  const char* suggested_name, char* out_path, int out_size);

// --- game host: HTTP + WebSocket over the native hotspot (module >= 1.5.0)
// The module serves the embedded client page and broadcasts JSON snapshots.
// If no hotspot is up, AppHostStart starts the native SoftAP with ssid/pass;
// ask for APP_PERM_NETWORK first. If the launcher's hotspot is already up it
// is reused and ssid/pass are ignored. `html` points at the client page
// (usually a blob in app flash); `snap` is a RAM buffer of at least
// `stride * 4` bytes; `conns` is WIFI_HOST_CONN_BYTES of app RAM used for the
// connection table. Returns 0, or a negative error. AppHostState() reports
// progress.
int  AppHostStart(const char* ssid, const char* pass,
                  const void* html, uint32_t html_len,
                  void* snap, uint32_t stride, uint32_t max,
                  void* conns, uint32_t conns_bytes);
void AppHostStop(void);

int  AppHostFeatures(void);   // bit0 = host supported
int  AppHostState(void);      // 0 off, 1 starting, 2 running, 3 error
int  AppHostClients(void);    // bitmask of connected WebSocket slots
const char* AppHostIp(void);  // dotted address, "" when not hosting
const char* AppHostSsid(void);

// Close the player's socket (module also bans the IP for 60 seconds).
void AppHostKick(int slot);

// Queue one JSON text frame for every connected player.
// Returns 0, -1 when no module, -3 when the snapshot ring is full.
int  AppHostBroadcast(const char* json);

// 1 when the module has picked up the newest broadcast (host_snap_ack has
// caught up with host_snap_seq). Use it to avoid overwriting a control
// message before the module has seen it.
int  AppHostSynced(void);

// Pop one connect/disconnect event. Returns 1 when out was filled.
#define APP_HOST_EV_CONNECT     1
#define APP_HOST_EV_DISCONNECT  2
typedef struct {
    int  type;      // APP_HOST_EV_*
    int  slot;      // WebSocket slot 0..2
    char ip[16];
} AppHostEvent;
int  AppHostPollEvent(AppHostEvent* out);

// Pop one text frame sent by a player. Returns 1 when out was filled.
#define APP_HOST_IN_MAX  120
typedef struct {
    int  slot;
    int  len;
    char data[APP_HOST_IN_MAX + 1];
} AppHostInput;
int  AppHostReadInput(AppHostInput* out);

#endif // _APP_API_H
