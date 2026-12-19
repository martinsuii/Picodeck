// Native WiFi module (core 1) control interface.
#ifndef _NATIVE_WIFI_H
#define _NATIVE_WIFI_H

#include "../include.h"

// Detect the module image and start it on core 1. Safe to call when the
// module is not installed: returns False and leaves the launcher unchanged.
Bool NativeWifiStart(void);

Bool NativeWifiPresent(void);
Bool NativeWifiFailed(void);
u32  NativeWifiFailStage(void);
void WifiBsodShow(void);
Bool NativeWifiReady(void);
Bool NativeWifiLinkUp(void);
int  NativeWifiRssi(void);
const char* NativeWifiIp(void);
int  NativeWifiClients(void);

// Hotspot (SoftAP) control. The hotspot is AP-only; starting it drops the
// station link and stopping it reconnects the saved station network.
Bool NativeWifiHotspotStart(const char* ssid, const char* pass, u8 channel);
Bool NativeWifiHotspotChannelSupported(void);
void NativeWifiHotspotStop(void);
Bool NativeWifiHotspotUp(void);
const char* NativeWifiHotspotIp(void);

// Plain HTTP GET (the module has no TLS). Returns a pointer to the module's
// 4 KB shared response buffer (not NUL-terminated) and sets *outLen. The
// buffer is overwritten by the next call, so consume it first.
// Returns NULL on failure.
const char* NativeWifiHttpGet(const char* url, int* outLen);

// Queue a protocol line for the module. Replies come back through
// NativeWifiPopReply().
void NativeWifiSend(const char* line);
Bool NativeWifiSendWait(const char* line, u32 timeout_ms);
Bool NativeWifiPopReply(char* out, int max);

// Stop core 1 before touching internal flash. Pause parks it in RAM and is
// reversible; Shutdown deinitialises the radio and resets core 1.
Bool NativeWifiPause(void);
void NativeWifiResume(void);
void NativeWifiShutdown(void);

// /wifi.cnf helpers (two lines: SSID, password). Kept for the ESP32 bridge;
// the native firmware also mirrors the newest entry there.
void WifiSaveCreds(const char* ssid, const char* pass);
Bool WifiLoadCreds(char* ssid, int ssidlen, char* pass, int passlen);

// Multi-network store (/wifi_networks.cnf), newest first.
#define WIFI_MAX_SAVED 16
typedef struct {
    char ssid[33];
    char pass[65];
} WifiSavedNet;

int  WifiLoadNetworks(WifiSavedNet* out, int max);
Bool WifiRememberNetwork(const char* ssid, const char* pass);
// Remove a saved network, or swap it with its neighbour (delta -1/+1).
Bool WifiForgetNetwork(const char* ssid);
Bool WifiMoveNetwork(int index, int delta);
// Read the store into an internal buffer for the saved-networks screen.
int  WifiGetNetworks(const WifiSavedNet** out);
void WifiCredentialPoll(void);      // consume the module's saved-credential slot

// Try the saved networks in order at boot / after leaving hotspot mode.
void NativeWifiSeedFromSd(void);
void NativeWifiAutoConnectRestart(void);
void NativeWifiAutoConnectPoll(void);

// Scan the network and wait for the module to publish results.
typedef struct { char ssid[33]; int rssi; } NativeWifiNet;
// Returns the number of entries, -1 when the module is not ready, -2 on timeout.
int NativeWifiScan(NativeWifiNet* out, int max, u32 timeout_ms);

// Battery: GP29 belongs to the radio once the module is running, so the
// launcher caches the value captured before start.
int LauncherBatMv(void);
void NativeWifiPublishBattery(void);


#endif
