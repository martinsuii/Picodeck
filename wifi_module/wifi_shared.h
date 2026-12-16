// Shared memory contract between the launcher (core 0) and the WiFi module
// (core 1). Both binaries include this file; the addresses are fixed.
#ifndef WIFI_SHARED_H
#define WIFI_SHARED_H

#include <stdint.h>

#define WIFI_SHARED_ADDR    0x20039000u   // 4 KB page between launcher RAM and module BSS
#define WIFI_MODULE_HDR     0x100001C0u   // right after the module's vector table
#define WIFI_HDR_MAGIC      0x314D4350u   // "PCM1"
#define WIFI_PROTO_VERSION  1u

#define WIFI_CMD_SLOTS  4
#define WIFI_REP_SLOTS  8
#define WIFI_LINE_MAX   160

// Game host (AP + HTTP/WebSocket server). Event and input rings are shared
// between the module and the app without going through the companion line
// protocol, so 30 Hz player input does not starve the status ring.
#define WIFI_HOST_EV_SLOTS  6
#define WIFI_HOST_IN_SLOTS  8
#define WIFI_HOST_IN_MAX    120
#define WIFI_HOST_CONN_BYTES 6144u   // app-owned connection table for the host
#define WIFI_HOST_CONN_HDR   16u     // magic + generation at the start of the table
#define WIFI_HOST_CONN_MAGIC 0x4B474850u // "PHGK"

typedef struct {
    uint8_t type;        // 1 = connected, 2 = disconnected
    uint8_t slot;        // WebSocket slot 0..2
    char    ip[16];
} wifi_host_ev_t;

typedef struct {
    uint8_t slot;
    uint8_t len;
    char    data[WIFI_HOST_IN_MAX + 1];   // NUL-terminated text frame
} wifi_host_in_t;

typedef struct {
    volatile uint32_t magic;      // module writes WIFI_HDR_MAGIC when ready
    volatile uint32_t ready;
    volatile uint32_t stopped;
    volatile uint32_t seq;        // odd while the status fields are being written
    volatile uint32_t link_up;
    volatile int32_t  rssi;
    volatile uint32_t clients;
    volatile int32_t  battery_mv;
    volatile uint32_t paused;
    volatile uint32_t pause_req;  // core 0 asks core 1 to park
    volatile uint32_t shutdown_req;
    volatile uint32_t stage;
    volatile char ssid[33];
    volatile char ip[16];
    volatile char state[24];

    volatile uint32_t cmd_head, cmd_tail;
    char cmd[WIFI_CMD_SLOTS][WIFI_LINE_MAX];

    volatile uint32_t rep_head, rep_tail;
    char rep[WIFI_REP_SLOTS][WIFI_LINE_MAX];

    // Latest scan results (shared directly so a long list cannot overflow
    // the reply ring).
    volatile uint32_t scan_gen;
    volatile uint32_t scan_count;
    char scan_ssid[16][33];
    int16_t scan_rssi[16];

    // Diagnostics appended for backward compatibility.
    volatile uint32_t version;
    volatile uint32_t fault_cfsr;
    volatile uint32_t fault_hfsr;

    // App HTTP client. The response body is written to the fixed app-side
    // buffer at WIFI_HTTP_BUF_ADDR (APP_NET_BUF_ADDR).
    volatile uint32_t http_state;   // 0 idle, 1 busy, 2 done, 3 error
    volatile uint32_t http_code;    // HTTP status code, if parsed
    volatile uint32_t http_len;     // bytes in the response buffer
    volatile int32_t  http_err;     // negative error when http_state == 3

    // Raw TCP sockets for apps (module >= 1.2.18). Buffers live in the app
    // side of the shared 4 KB net area:
    //   sock 0: RX 0x20038000, TX 0x20038400
    //   sock 1: RX 0x20038800, TX 0x20038C00
    // HTTP GET uses the whole 4 KB, so do not mix sockets and HTTP.
    volatile uint32_t net_features;      // bit0 = raw sockets available
    volatile uint32_t net_state[2];      // 0 idle,1 dns,2 connecting,3 open,4 closed,5 error
    volatile int32_t  net_err[2];
    volatile uint32_t net_rx_len[2];     // app clears to 0 after reading
    volatile uint32_t net_tx_len[2];     // app fills, module clears after send
    volatile uint32_t net_events[2];     // bit0 connected, bit1 closed, bit2 error

    // Hotspot (SoftAP) state, module >= 1.4.0. The hotspot is AP-only.
    volatile uint32_t ap_state;          // 0 off, 1 starting, 2 up, 3 error
    volatile uint32_t ap_up;
    volatile uint32_t ap_clients;
    volatile char     ap_ip[16];
    volatile char     ap_ssid[33];

    // Last successfully connected station credentials. The module publishes
    // them; the launcher saves them to /wifi_networks.cnf and acknowledges by
    // copying cred_seq to cred_ack. Keeping the ack lets a save survive the
    // launcher being in a submenu when the link comes up.
    volatile uint32_t cred_seq;
    volatile uint32_t cred_ack;
    volatile char     cred_ssid[33];
    volatile char     cred_pass[65];

    // ---------------------------------------------------------------------
    // Game host (module >= 1.5.0). Append-only: the launcher only reads the
    // fields above, and older apps never look here. The AP itself is the
    // native hotspot above; these fields add the HTTP/WebSocket server.
    // ---------------------------------------------------------------------
    volatile uint32_t host_features;     // bit0 = HTTP/WebSocket host
    volatile uint32_t host_state;        // 0 off, 1 starting, 2 running, 3 error
    volatile uint32_t host_clients;      // bitmask of connected WebSocket slots
    volatile uint32_t host_snap_seq;     // app increments after writing a snapshot
    volatile uint32_t host_snap_ack;     // module: highest seq it has started sending
    volatile uint32_t host_snap_len;     // current snapshot length
    volatile uint32_t host_snap_addr;    // base of the snapshot ring (app RAM)
    volatile uint32_t host_snap_stride;// bytes per snapshot slot (app RAM)
    volatile uint32_t host_snap_max;     // largest snapshot the app will write
    volatile uint32_t host_in_head, host_in_tail;
    volatile uint32_t host_ev_head, host_ev_tail;
    volatile uint32_t host_html_addr;    // client page in app flash (XIP)
    volatile uint32_t host_html_len;
    volatile char host_ip[16];
    volatile char host_ssid[33];
    wifi_host_ev_t host_ev[WIFI_HOST_EV_SLOTS];
    wifi_host_in_t host_in[WIFI_HOST_IN_SLOTS];
    volatile char netmask[16];   // station/AP netmask, e.g. 255.255.255.0
    volatile uint32_t ap_features; // bit0 = HOTSPOT START accepts channel
} wifi_shared_t;

#define WIFI_NET_SOCKETS   2
#define WIFI_NET_BUF_SIZE  1024u
#define WIFI_NET_RX(i)     (WIFI_HTTP_BUF_ADDR + (uint32_t)(i) * 0x800u)
#define WIFI_NET_TX(i)     (WIFI_HTTP_BUF_ADDR + (uint32_t)(i) * 0x800u + 0x400u)

#define WIFI_NET_FEATURE_SOCKETS  1u
#define WIFI_FEATURE_HOTSPOT      1u
#define WIFI_AP_FEATURE_CHANNEL   1u
#define WIFI_HOST_FEATURE_HOST    1u
#define WIFI_HOST_FEATURE_GAME    2u   // 1 KB request buffer + 6 KB app table
#define WIFI_PROTO_VERSION_STR    "1.6.0"

#define WIFI_HTTP_BUF_ADDR  0x20038000u
#define WIFI_HTTP_BUF_SIZE  0x1000u

#define WIFI_SHARED ((wifi_shared_t *)WIFI_SHARED_ADDR)

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t entry;    // absolute address of wifi_module_entry
    uint32_t shared;   // WIFI_SHARED_ADDR
} wifi_hdr_t;

#endif
