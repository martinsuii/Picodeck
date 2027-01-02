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
#define APP_PERM_ESP32     (1u << 5)   // AppEsp32* serial control link

// Returns 1 if every bit in perms is granted, 0 if the user denied it.
// Prompts on first use unless already granted.
int  AppPermission(uint32_t perms, const char* reason);
int  AppHasPermission(uint32_t perms);

// --- USB device ------------------------------------------------------------
// Require APP_PERM_USB. Takes over the USB port; class drivers are selected
// by defining USE_USB_DEV_* before #include "include.h" in the app.
#ifndef APP_API_NO_USB_DESC
int  AppUsbInit(const sUsbDevSetupDesc* desc);
#endif

// --- USB host / mass storage ----------------------------------------------
// Switches the port to host mode (require APP_PERM_USB). Plug the stick in
// through an OTG adapter that supplies VBUS. Only LUN 0, Bulk-Only Transport.
// Block size is normally 512; the file manager uses FatFs on top.
int      AppUsbHostInit(void);
void     AppUsbHostExit(void);
int      AppUsbMscPresent(void);
uint32_t AppUsbMscBlockCount(void);
uint32_t AppUsbMscBlockSize(void);
int      AppUsbMscRead(uint32_t lba, void* buf, uint32_t count);
int      AppUsbMscWrite(uint32_t lba, const void* buf, uint32_t count);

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

// HTTP GET. http:// goes direct; https:// is transparently routed through the
// installed SD proxy when active (otherwise returns an error). The app never
// sees the proxy IP or token. Returns body length (headers included) or a
// negative error. Do not use HTTP and raw sockets at the same time: they share
// the same 4 KB network scratch area.
int AppHttpGet(const char* url, char* out, int max);


// --- ESP32 control link (martinsuii/esp32-ctrl over UART0) -----------------
// Uses UART0 on GP0 (TX -> ESP32 GPIO3/RX0) and GP1 (RX <- ESP32 GPIO1/TX0),
// 115200 8N1, common GND. Requires APP_PERM_ESP32 on first use. The firmware
// speaks newline JSON with request ids; async {"event":...} lines are passed
// to the event handler while waiting for a reply, or returned by PollEvent.
// Typed helpers return APP_ESP32_OK (0), a byte count >= 0, or a negative
// APP_ESP32_ERR_*. Remote ok:false replies use APP_ESP32_ERR_REMOTE and the
// message is available from AppEsp32LastError(). Do not use GP0/GP1 or UART0
// directly while this API is active. All commands in esp32-ctrl/docs.md are
// reachable with AppEsp32Command().
#define APP_ESP32_TX_PIN 0
#define APP_ESP32_RX_PIN 1
#define APP_ESP32_BAUD   115200u
#define APP_ESP32_DEFAULT_TIMEOUT_MS 1500u

#define APP_ESP32_OK           0
#define APP_ESP32_ERR_DENIED  (-1)
#define APP_ESP32_ERR_TIMEOUT (-2)
#define APP_ESP32_ERR_BUFFER  (-3)
#define APP_ESP32_ERR_TOOLONG (-4)
#define APP_ESP32_ERR_REMOTE  (-5)
#define APP_ESP32_ERR_PARSE   (-6)

// Configure UART0 and ask APP_PERM_ESP32 once. Returns APP_ESP32_OK or
// APP_ESP32_ERR_DENIED. Other calls initialize automatically.
int  AppEsp32Init(void);
// Send "ping". Returns 1 when the board answers ok:true, 0 otherwise.
int  AppEsp32Ping(uint32_t timeout_ms);
// Send one esp32-ctrl command (text, without the wrapping JSON/id). Fills
// response with the full JSON reply line (matching this request's id).
// Returns the reply length (>0, even for ok:false), or APP_ESP32_ERR_*.
// timeout_ms == 0 uses APP_ESP32_DEFAULT_TIMEOUT_MS.
int  AppEsp32Command(const char* command, char* response, int max,
                     uint32_t timeout_ms);
// 1 when the JSON response has ok:true, else 0.
int  AppEsp32Ok(const char* response);
// Last error string from a matching response, or "" after ok:true.
const char* AppEsp32LastError(void);

// Extract a field from a JSON object/response. Return 1 when found/parsed,
// 0 when missing/not that type, negative when a string does not fit.
int  AppEsp32JsonInt(const char* json, const char* key, int* out);
int  AppEsp32JsonBool(const char* json, const char* key, int* out);
int  AppEsp32JsonStr(const char* json, const char* key, char* out, int max);

// Async event lines ({"event":"...",...}). The handler is called for events
// seen while AppEsp32Command waits; keep it short and do not call API from it.
// Do not use both the handler and PollEvent for the same stream unless ready
// to handle whichever sees each event first.
typedef void (*AppEsp32EventHandler)(const char* json);
void AppEsp32SetEventHandler(AppEsp32EventHandler handler);
// Wait for one event line into out. Returns line length (>0), 0 on timeout,
// or APP_ESP32_ERR_*. timeout_ms == 0 polls without waiting when no byte is
// pending (an in-progress line still finishes).
int  AppEsp32PollEvent(char* out, int max, uint32_t timeout_ms);

// GPIO (typed wrappers). Pulse timeout follows duration_ms.
int AppEsp32GpioMode(int pin, const char* mode);
int AppEsp32GpioWrite(int pin, int value);
int AppEsp32GpioRead(int pin, int* value);
int AppEsp32GpioToggle(int pin, int* value);
int AppEsp32GpioPwm(int pin, int freq_hz, int duty, int resolution_bits);
int AppEsp32GpioPwmStop(int pin);
int AppEsp32GpioAdc(int pin, int atten, int* raw, int* mv); // atten <0 = default
int AppEsp32GpioDac(int pin, int value);
int AppEsp32GpioTouch(int pin, int* value);
int AppEsp32GpioPulse(int pin, int duration_ms, const char* edge, int* count);
int AppEsp32GpioIrqWatch(int pin, const char* edge, const char* pull);
int AppEsp32GpioIrqUnwatch(int pin);

// I2C (read/write return byte count or APP_ESP32_ERR_*; len 1..256).
int AppEsp32I2cInit(int sda, int scl, uint32_t freq_hz);
int AppEsp32I2cScan(uint8_t* addresses, int max);
int AppEsp32I2cRead(int addr, int reg, void* out, int len);
int AppEsp32I2cWrite(int addr, int reg, const void* data, int len);
int AppEsp32I2cRawRead(int addr, void* out, int len);
int AppEsp32I2cRawWrite(int addr, const void* data, int len);

// SPI (tx/rx lengths 1..512; transfer/write return byte count).
int AppEsp32SpiInit(int sck, int miso, int mosi, int cs,
                    uint32_t freq_hz, int mode, int lsb);
int AppEsp32SpiCs(int value);
int AppEsp32SpiTransfer(const void* tx, void* rx, int len);
int AppEsp32SpiWrite(const void* tx, int len);

// ESP32 UART1/2 (ports 1 or 2; data lengths up to 512 bytes).
int AppEsp32UartInit(int port, int tx, int rx, int baud, int rxbuf);
int AppEsp32UartWrite(int port, const void* data, int len);
int AppEsp32UartRead(int port, void* out, int max);
int AppEsp32UartEnd(int port);

// Peripherals.
int AppEsp32Rgb(int pin, int r, int g, int b);
int AppEsp32Tone(int pin, int freq_hz, int duration_ms);
int AppEsp32ToneStop(int pin);
int AppEsp32Servo(int pin, int angle);
int AppEsp32ServoStop(int pin);

// ESP32's own WiFi (independent of PicoDeck's native WiFi module).
typedef struct {
    char ssid[33];
    int  rssi;
    int  channel;
    char bssid[18];
    char auth[20];
} AppEsp32WifiNet;

typedef struct {
    int  connected;
    char mode[8];
    int  status;
    char ssid[33];
    int  rssi;
    char bssid[18];
    char ip[16];
    char gateway[16];
    char subnet[16];
    char dns[16];
    char hostname[33];
    int  channel;
    int  txpower;
    int  monitor_active;
    char ap_ssid[33];
    char ap_ip[16];
    int  ap_clients;
} AppEsp32WifiStatus;

int AppEsp32WifiGetStatus(AppEsp32WifiStatus* out);
// Fills up to max networks; returns count (>=0) or APP_ESP32_ERR_*.
// timeout_ms == 0 uses 15 s.
int AppEsp32WifiScan(AppEsp32WifiNet* out, int max, uint32_t timeout_ms);
// Returns 0 when connected, 1 when accepted but not connected, or error.
int AppEsp32WifiConnect(const char* ssid, const char* pass,
                        uint32_t timeout_ms);
int AppEsp32WifiDisconnect(void);
int AppEsp32WifiMode(const char* mode);

// --- ESP32 WiFi monitor + sniffer (esp32-ctrl >= 1.1.1) -------------------
// Monitor mode requires STA disconnected and no AP with clients; starting it
// disconnects STA. `wifi mon deauth` and beacon simulation additionally need
// AppEsp32MonArm() each monitor session (stopping monitor mode disarms).
// Active 802.11 TX is for networks you own or are explicitly authorized to
// test. Raw wifi.pkt/wifi.mgmt events arrive through the event handler or
// AppEsp32PollEvent; parse top-level fields with AppEsp32JsonStr/Int.
typedef struct {
    char bssid[18];
    char ssid[33];
    int  channel;
    int  rssi;
    int  last_seen_ms;
    int  age_ms;
    int  beacons;
    int  deauths;
} AppEsp32MonAp;

typedef struct {
    char mac[18];
    char bssid[18];      // empty when the BSSID is unknown
    int  rssi;
    int  last_seen_ms;
    int  age_ms;
    int  packets;
    int  deauths;
} AppEsp32MonClient;

typedef struct {
    int  active;
    int  channel;
    int  hopping;
    int  dwell_ms;
    int  stream;
    int  maxlen;
    int  filter_mask;
    int  csi;
    int  decode;
    int  armed;
    int  beacon_active;
    int  total;
    int  mgmt;
    int  ctrl;
    int  data;
    int  misc;
    int  dropped;
    int  beacon_seen;
    int  probe_req_seen;
    int  probe_resp_seen;
    int  auth_seen;
    int  deauth_seen;
    int  disassoc_seen;
    int  aps;
    int  clients;
} AppEsp32MonStats;

typedef struct {
    char bssid[18];
    char client[18];
    int  count;
    int  sent;
    int  failed;
    int  reason;
    int  channel;
} AppEsp32MonDeauthResult;

typedef struct {
    int  running;
    char ssid[33];
    char bssid[18];
    int  interval_ms;
    int  remaining;      // -1 = infinite
    int  sent;
    int  channel;
} AppEsp32MonBeaconStatus;

// Start monitor mode on channel 1..14; channel <= 0 uses the firmware
// default (1). Stop also disables CSI and disarms active TX.
int AppEsp32MonStart(int channel);
int AppEsp32MonStop(void);
// Packet counters, sniffer table sizes and flags from `wifi mon stats`.
int AppEsp32MonStatsGet(AppEsp32MonStats* out);
// Consent gate for active TX (deauth/beacon) in this monitor session.
int AppEsp32MonArm(void);
int AppEsp32MonDisarm(void);
// Emit decoded wifi.mgmt events (on=1) or suppress them (on=0).
int AppEsp32MonDecode(int on);
// Sniffer tables (up to 64 APs); returns count (>=0) or APP_ESP32_ERR_*.
int AppEsp32MonAps(AppEsp32MonAp* out, int max);
// Observed clients (up to 128); bssid NULL/empty lists all, otherwise only
// clients seen under that BSSID. Returns count (>=0) or APP_ESP32_ERR_*.
int AppEsp32MonClients(const char* bssid, AppEsp32MonClient* out, int max);
// Clear sniffer tables, management counters and monitor totals.
int AppEsp32MonClear(void);
// Send deauth frames: bssid and client (MAC or "broadcast"); count 1..200,
// reason 0..65535, interval_ms 10..1000, channel 0 keeps current (1..14
// switches and stops hopping). count/interval_ms <= 0 use firmware defaults
// (1 / 20 ms); reason < 0 uses 7. out may be NULL. Blocking; duration is
// (count-1)*interval_ms plus serial overhead.
int AppEsp32MonDeauth(const char* bssid, const char* client, int count,
                      int reason, int interval_ms, int channel,
                      AppEsp32MonDeauthResult* out);
// Start/stop/query the non-blocking beacon simulator. ssid is 1..32 bytes;
// bssid NULL/empty/"-" picks a random locally administered address;
// interval_ms 50..5000 (<=0 uses 100); count 0..100000, 0 = infinite.
// Start fills out with running=1 (out may be NULL).
int AppEsp32MonBeaconStart(const char* ssid, const char* bssid,
                           int interval_ms, int count,
                           AppEsp32MonBeaconStatus* out);
// Stop the beacon job; *sent (optional) receives frames sent so far.
int AppEsp32MonBeaconStop(int* sent);
int AppEsp32MonBeaconStatusGet(AppEsp32MonBeaconStatus* out);

// --- ESP32 mDNS responder and discovery (esp32-ctrl >= 1.1.0) -------------
// The ESP32 must have a WiFi IP (STA connected or SoftAP up). Start the
// responder before service/query commands. All return APP_ESP32_OK or
// APP_ESP32_ERR_*; remote error text is in AppEsp32LastError().
typedef struct {
    int  running;
    char hostname[64];
    char host[72];       // <hostname>.local
    char ip[16];
    char instance[64];
} AppEsp32MdnsStatus;

typedef struct {
    char hostname[64];
    char instance[64];
    char address[16];
    int  port;
} AppEsp32MdnsResult;

// hostname may be NULL/empty to use the firmware default.
int AppEsp32MdnsStart(const char* hostname);
int AppEsp32MdnsStop(void);
// Restart and clear all services/TXT/instance; hostname NULL keeps current.
int AppEsp32MdnsReset(const char* hostname);
int AppEsp32MdnsSetInstance(const char* name);
int AppEsp32MdnsGetStatus(AppEsp32MdnsStatus* out);
// Leading underscores are optional (e.g. "http" / "tcp").
int AppEsp32MdnsServiceAdd(const char* service, const char* proto, int port);
int AppEsp32MdnsServiceTxt(const char* service, const char* proto,
                           const char* key, const char* value);
// Blocking query; fills up to max results and returns the count (>=0).
int AppEsp32MdnsQuery(const char* service, const char* proto,
                      AppEsp32MdnsResult* out, int max);
// Resolve a .local host. timeout_ms == 0 uses firmware default (2000 ms).
// Writes the dotted IP to ip and returns APP_ESP32_OK on success.
int AppEsp32MdnsResolve(const char* hostname, uint32_t timeout_ms,
                        char* ip, int ip_max);

// --- ESP32 credits (esp32-ctrl >= 1.1.0) ----------------------------------
typedef struct {
    char name[24];
    char version[16];
    char author[32];
    char repo[64];
} AppEsp32Credits;

// Fetch name/version/author/repo; use AppEsp32Command("credits", ...) for
// the longer built_with and credits fields.
int AppEsp32CreditsGet(AppEsp32Credits* out);

// --- ESP32 TLS settings (esp32-ctrl >= 1.1.2) ------------------------------
// Configures certificate verification for HTTPS (net http*, sys ota),
// net tcp ... tls and net mqtt ... tls. Verification is on by default and
// needs a PEM CA on the ESP32's LittleFS; insecure mode disables it. Settings
// persist in NVS. DTLS (UDP TLS) is not supported.
typedef struct {
    int  insecure;
    char mode[16];       // "ca", "insecure", "unconfigured", "ca_error", "error"
    char ca_path[64];
    int  ca_loaded;
    char ca_error[80];   // populated when the CA file cannot be read
} AppEsp32TlsStatus;

int AppEsp32TlsGetStatus(AppEsp32TlsStatus* out);
// Validate and save a PEM CA file already written to LittleFS; path NULL/empty
// or "-" clears the saved path. bytes_out (optional) receives the CA size.
int AppEsp32TlsSetCa(const char* path, int* bytes_out);
int AppEsp32TlsClear(void);
// 1 disables certificate verification (testing/self-signed only), 0 re-enables.
int AppEsp32TlsSetInsecure(int on);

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
