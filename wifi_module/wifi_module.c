// ****************************************************************************
//
//                PicoDeck - native WiFi module
//
//   Runs on core 1 inside the game flash region and is started by the
//   launcher at boot. It owns the Pico W radio (CYW43439) and the lwIP stack,
//   and serves the Companion Link protocol on TCP port 2323.
//
//   The launcher (core 0) talks to it through a fixed shared page:
//     - status block (link state, IP, RSSI, clients)
//     - command ring  (launcher -> module)
//     - reply ring    (module -> launcher)
//
//   This image is NOT bootable: it has no own runtime init. The launcher calls
//   wifi_module_entry() on core 1; the entry sets up its own RAM vector table.
//
//   WiFi credentials come from the launcher (read from /wifi.cfg on the SD
//   card) or from WIFI CONNECT over USB/TCP. They live in RAM only: this
//   module never writes internal flash, so it can never stall core 0.
//
// ****************************************************************************

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>

#include "pico.h"
#include "pico/time.h"
#include "pico/cyw43_arch.h"
#include "hardware/sync.h"
#include "hardware/irq.h"
#include "hardware/resets.h"
#include "hardware/regs/addressmap.h"
#include "lwip/tcp.h"
#include "lwip/netif.h"
#include "lwip/ip4_addr.h"
#include "lwip/dns.h"
#include "lwip/err.h"

#include "wifi_shared.h"
#include "wifi_ap.h"
#include "wifi_web.h"
#include "wifi_mdns.h"
#include "wifi_dns.h"

#define LINK_PORT 2323
#define MODULE_VERSION "1.6.0"

// ---------------------------------------------------------------------------
// startup without crt0
// ---------------------------------------------------------------------------

extern char __data_start__[];
extern char __data_end__[];
extern char __etext[];
extern char __bss_start__[];
extern char __bss_end__[];

extern void runtime_init_install_ram_vector_table(void);
extern void __aeabi_mem_init(void);
extern uint32_t aeabi_bits_funcs[];
extern bool rom_funcs_lookup(uint32_t *table, unsigned int count);
extern void runtime_init_spin_locks_reset(void);
void wifi_module_entry(void);
void wifi_module_start(void);

__attribute__((used))
const wifi_hdr_t wifi_hdr = {
    WIFI_HDR_MAGIC,
    WIFI_PROTO_VERSION,
    (uint32_t)(uintptr_t)&wifi_module_entry,
    (uint32_t)WIFI_SHARED_ADDR,
};

// No crt0 ran, so copy .data and zero .bss ourselves. This must NOT use
// memcpy/memset: the SDK wraps them in __wrap_* which jump through the
// aeabi_mem_funcs table, and that table is only filled in by
// __aeabi_mem_init() (normally called from the runtime init we skip).
static void startup_copy(volatile uint32_t* dst, const volatile uint32_t* src, uint32_t words)
{
    for (uint32_t i = 0; i < words; i++) dst[i] = src[i];
}

static void startup_zero(volatile uint32_t* dst, uint32_t words)
{
    for (uint32_t i = 0; i < words; i++) dst[i] = 0;
}

static void module_startup(void)
{
    __asm volatile("cpsid i" ::: "memory");

    startup_copy((volatile uint32_t*)__data_start__, (const volatile uint32_t*)__etext,
                 (uint32_t)(__data_end__ - __data_start__) / 4);
    startup_zero((volatile uint32_t*)__bss_start__,
                 (uint32_t)(__bss_end__ - __bss_start__) / 4);

    // Resolve the ROM memcpy/memset and bit-op pointers before anything uses
    // them. Missing __aeabi_bits_init is what made __ctzsi2 jump to 0x3354.
    __aeabi_mem_init();
    rom_funcs_lookup(aeabi_bits_funcs, 4);

    // Copy the flash vector table into RAM and point this core's VTOR at it.
    // Core 0 keeps its own VTOR, so the two runtimes do not interfere.
    runtime_init_install_ram_vector_table();

    __asm volatile("cpsie i" ::: "memory");
}

// ---------------------------------------------------------------------------
// shared state
// ---------------------------------------------------------------------------

static wifi_shared_t *const sh = WIFI_SHARED;

static char g_ssid[33];
static char g_pass[65];
static bool g_connected_once;
static bool g_link_was_up;
static bool g_cred_published;

// TCP server
typedef struct {
    struct tcp_pcb *pcb;
    char buf[1088];       // >= TCP window, so a full pbuf chunk always fits
    int len;
    bool rpc_stream;      // FS PUT / THEME PUT data lines go to the launcher
} conn_t;

static conn_t g_conns[2];
static struct tcp_pcb *g_listen;

// ---------------------------------------------------------------------------
// status
// ---------------------------------------------------------------------------

static bool wifi_up(void)
{
    return cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) == CYW43_LINK_UP;
}

static void wifi_ip(char *out, size_t n)
{
    out[0] = 0;
    if (!wifi_up()) return;
    const ip4_addr_t *ip = netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]);
    if (ip4_addr_isany_val(*ip)) return;
    snprintf(out, n, "%s", ip4addr_ntoa(ip));
}

static int wifi_rssi(void)
{
    int32_t rssi = 0;
    if (!wifi_up()) return 0;
    cyw43_wifi_get_rssi(&cyw43_state, &rssi);
    return (int)rssi;
}

static int clients_count(void)
{
    int n = 0;
    for (int i = 0; i < 2; i++)
        if (g_conns[i].pcb) n++;
    return n;
}

static void status_publish(void)
{
    char ip[16];
    bool hosting = wifi_ap_active();
    const char *ap_ip = wifi_ap_ip();
    const char *ap_ssid = wifi_ap_ssid();
    int ap_clients = wifi_ap_clients();

    if (hosting) {
        snprintf(ip, sizeof(ip), "%s", ap_ip);
    } else {
        wifi_ip(ip, sizeof(ip));
    }

    int ls = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    const char *state = "disconnected";
    if (hosting) state = "hotspot";
    else if (ls == CYW43_LINK_UP) state = "connected";
    else if (ls == CYW43_LINK_JOIN) state = "joining";
    else if (ls == CYW43_LINK_NOIP) state = "no ip";
    else if (ls == CYW43_LINK_FAIL) state = "link failed";
    else if (ls == CYW43_LINK_NONET) state = "no network";
    else if (ls == CYW43_LINK_BADAUTH) state = "bad auth";

    char mask[16];
    mask[0] = 0;
    if (hosting) {
        snprintf(mask, sizeof(mask), "255.255.255.0");
    } else if (ls == CYW43_LINK_UP) {
        const ip4_addr_t *nm = netif_ip4_netmask(&cyw43_state.netif[CYW43_ITF_STA]);
        if (nm && !ip4_addr_isany_val(*nm)) snprintf(mask, sizeof(mask), "%s", ip4addr_ntoa(nm));
    }

    sh->seq++;
    __dmb();
    sh->link_up = (hosting || ls == CYW43_LINK_UP) ? 1 : 0;
    sh->rssi = hosting ? 0 : wifi_rssi();
    strncpy((char *)sh->state, state, sizeof(sh->state) - 1);
    sh->state[sizeof(sh->state) - 1] = 0;
    sh->clients = (uint32_t)clients_count();
    strncpy((char *)sh->ssid, hosting ? ap_ssid : g_ssid, sizeof(sh->ssid) - 1);
    sh->ssid[sizeof(sh->ssid) - 1] = 0;
    strncpy((char *)sh->ip, ip, sizeof(sh->ip) - 1);
    sh->ip[sizeof(sh->ip) - 1] = 0;
    strncpy((char *)sh->netmask, mask, sizeof(sh->netmask) - 1);
    sh->netmask[sizeof(sh->netmask) - 1] = 0;

    sh->ap_state = wifi_ap_state();
    sh->ap_up = hosting ? 1u : 0u;
    sh->ap_clients = (uint32_t)ap_clients;
    strncpy((char *)sh->ap_ip, ap_ip, sizeof(sh->ap_ip) - 1);
    sh->ap_ip[sizeof(sh->ap_ip) - 1] = 0;
    strncpy((char *)sh->ap_ssid, ap_ssid, sizeof(sh->ap_ssid) - 1);
    sh->ap_ssid[sizeof(sh->ap_ssid) - 1] = 0;
    __dmb();
    sh->seq++;
}

// Publish the credentials of a newly connected station network. The launcher
// writes them to /wifi_networks.cnf and acknowledges through cred_ack. Only
// one unsaved record is held, so a save cannot be lost while the launcher is
// in a submenu.
static void cred_publish_if_needed(void)
{
    if (wifi_ap_active()) return;

    bool up = wifi_up();
    if (!up) {
        g_link_was_up = false;
        g_cred_published = false;
        return;
    }
    if (g_cred_published || !g_ssid[0]) return;
    if (sh->cred_seq != sh->cred_ack) return;   // previous save not consumed

    strncpy((char *)sh->cred_ssid, g_ssid, sizeof(sh->cred_ssid) - 1);
    sh->cred_ssid[sizeof(sh->cred_ssid) - 1] = 0;
    strncpy((char *)sh->cred_pass, g_pass, sizeof(sh->cred_pass) - 1);
    sh->cred_pass[sizeof(sh->cred_pass) - 1] = 0;
    __dmb();
    sh->cred_seq = sh->cred_seq + 1;
    g_cred_published = true;
    g_link_was_up = true;
}

// ---------------------------------------------------------------------------
// replies
// ---------------------------------------------------------------------------

static void tcp_send(struct tcp_pcb *pcb, const char *line)
{
    if (!pcb || pcb->state == CLOSED) return;
    size_t n = strlen(line);
    if (n) tcp_write(pcb, line, n, TCP_WRITE_FLAG_COPY);
    tcp_write(pcb, "\n", 1, TCP_WRITE_FLAG_COPY);
    tcp_output(pcb);
}

static uint32_t rep_free(void)
{
    uint32_t head = sh->rep_head;
    uint32_t tail = sh->rep_tail;
    uint32_t used = head - tail;
    return used >= WIFI_REP_SLOTS ? 0 : WIFI_REP_SLOTS - used;
}

static bool ring_push(const char *line)
{
    uint32_t head = sh->rep_head;
    uint32_t tail = sh->rep_tail;
    if (head - tail >= WIFI_REP_SLOTS) return false;  // launcher is slow
    strncpy(sh->rep[head & (WIFI_REP_SLOTS - 1)], line, WIFI_LINE_MAX - 1);
    sh->rep[head & (WIFI_REP_SLOTS - 1)][WIFI_LINE_MAX - 1] = 0;
    __dmb();
    sh->rep_head = head + 1;
    return true;
}

static void reply(struct tcp_pcb *pcb, const char *line)
{
    if (pcb) tcp_send(pcb, line);
    else (void)ring_push(line);
}

// ---------------------------------------------------------------------------
// launcher RPC bridge
//
// Commands that need core 0 (SD, apps, themes, reboot) are forwarded to the
// launcher through the reply ring as "#C <conn> <line>". The launcher answers
// with "#R <conn> <line>" in the command ring; process_commands() delivers it
// to the TCP connection.
// ---------------------------------------------------------------------------

static int conn_index(struct tcp_pcb *pcb)
{
    for (int i = 0; i < 2; i++)
        if (g_conns[i].pcb == pcb) return i;
    return -1;
}

static conn_t *conn_by_pcb(struct tcp_pcb *pcb)
{
    int i = conn_index(pcb);
    return i >= 0 ? &g_conns[i] : NULL;
}

static bool line_needs_rpc(const char *line)
{
    if (!line || !line[0]) return false;
    if (!strncmp(line, "FS ", 3)) return true;
    if (!strcmp(line, "FS")) return true;
    if (!strcmp(line, "APPS")) return true;
    if (!strcmp(line, "THEMES")) return true;
    if (!strncmp(line, "THEME ", 6)) return true;
    if (!strncmp(line, "LAUNCH ", 7)) return true;
    if (!strcmp(line, "HOME")) return true;
    if (!strcmp(line, "REBOOT")) return true;
    if (!strcmp(line, "BOOTSEL")) return true;
    if (!strncmp(line, "STORE ", 6)) return true;
    return false;
}

static bool rpc_forward(int conn, const char *line)
{
    if (conn < 0 || conn >= 2 || !line) return false;
    if (rep_free() == 0) return false;

    char buf[WIFI_LINE_MAX];
    snprintf(buf, sizeof(buf), "#C %d %s", conn, line);
    return ring_push(buf);
}

// ---------------------------------------------------------------------------
// WiFi commands
// ---------------------------------------------------------------------------

static int scan_result_count;
static bool scan_running;
static bool scan_done;

typedef struct {
    char ssid[33];
    int32_t rssi;
} scan_item_t;

static scan_item_t g_scan[16];

static int scan_cb(void *env, const cyw43_ev_scan_result_t *res)
{
    (void)env;
    if (!res) {
        scan_running = false;
        scan_done = true;
        return 0;
    }
    int n = res->ssid_len;
    if (n <= 0) return 0;
    if (n > 32) n = 32;
    for (int i = 0; i < scan_result_count; i++) {
        if ((int)strlen(g_scan[i].ssid) == n &&
            memcmp(g_scan[i].ssid, res->ssid, (size_t)n) == 0) {
            if (res->rssi > g_scan[i].rssi) g_scan[i].rssi = res->rssi;
            return 0;
        }
    }
    if (scan_result_count < 16) {
        memcpy(g_scan[scan_result_count].ssid, res->ssid, (size_t)n);
        g_scan[scan_result_count].ssid[n] = 0;
        g_scan[scan_result_count].rssi = res->rssi;
        scan_result_count++;
    }
    return 0;
}

static void start_scan(void)
{
    if (scan_running) return;
    scan_result_count = 0;
    scan_done = false;
    scan_running = true;
    cyw43_wifi_scan_options_t opts;
    memset(&opts, 0, sizeof(opts));
    if (cyw43_wifi_scan(&cyw43_state, &opts, NULL, scan_cb) != 0) {
        scan_running = false;
        scan_done = true;
    }
}

static void broadcast(const char *line)
{
    for (int i = 0; i < 2; i++)
        if (g_conns[i].pcb) tcp_send(g_conns[i].pcb, line);
    ring_push(line);
}

static void publish_scan_results(void)
{
    char buf[64];

    // Shared copy first: the launcher's UI reads this, so a burst of lines
    // can never overflow the small reply ring.
    int n = scan_result_count;
    if (n > 16) n = 16;
    sh->scan_count = (uint32_t)n;
    for (int i = 0; i < n; i++) {
        strncpy(sh->scan_ssid[i], g_scan[i].ssid, sizeof(sh->scan_ssid[i]) - 1);
        sh->scan_ssid[i][sizeof(sh->scan_ssid[i]) - 1] = 0;
        sh->scan_rssi[i] = (int16_t)g_scan[i].rssi;
    }
    __dmb();
    sh->scan_gen = sh->scan_gen + 1;

    // TCP clients still get the line protocol.
    snprintf(buf, sizeof(buf), "SCAN %d", n);
    broadcast(buf);
    for (int i = 0; i < n; i++) {
        snprintf(buf, sizeof(buf), "%ld %s", (long)g_scan[i].rssi, g_scan[i].ssid);
        broadcast(buf);
    }
    broadcast("END");
}

// ---------------------------------------------------------------------------
// HTTP GET client (app API)
// ---------------------------------------------------------------------------

#define HTTP_TIMEOUT_MS   10000u
#define HTTP_DEFAULT_PORT 80

static struct tcp_pcb *http_pcb;
static ip_addr_t http_ip;
static char http_host[48];
static char http_path[112];
static u16_t http_port;
static uint32_t http_start_ms;
static bool http_active;
static uint32_t http_header_end;   // body offset once headers are complete
static uint32_t http_body_len;     // expected body bytes, if Content-Length is known
static bool http_have_len;
static bool http_via_proxy;

// Optional HTTPS proxy (configured by the launcher through PROXY SET).
typedef struct {
    char token[17];
    ip_addr_t ip;
    uint16_t port;
    bool enabled;
} wifi_proxy_cfg_t;
static wifi_proxy_cfg_t g_proxy;

static void http_abort(int32_t err)
{
    if (http_pcb) {
        tcp_arg(http_pcb, NULL);
        tcp_recv(http_pcb, NULL);
        tcp_err(http_pcb, NULL);
        tcp_abort(http_pcb);
        http_pcb = NULL;
    }
    http_active = false;
    sh->http_err = err;
    __dmb();
    sh->http_state = 3;
}

static void http_done(void)
{
    if (http_pcb) {
        tcp_arg(http_pcb, NULL);
        tcp_recv(http_pcb, NULL);
        tcp_err(http_pcb, NULL);
        tcp_close(http_pcb);
        http_pcb = NULL;
    }
    http_active = false;
    __dmb();
    sh->http_state = 2;
}

static void http_parse_code(const char *b, uint32_t n)
{
    if (n < 12) return;
    if (b[0] != 'H' || b[1] != 'T' || b[2] != 'T' || b[3] != 'P' || b[4] != '/')
        return;
    for (uint32_t i = 5; i + 3 < n; i++) {
        if (b[i] == ' ' &&
            b[i+1] >= '1' && b[i+1] <= '5' &&
            b[i+2] >= '0' && b[i+2] <= '9' &&
            b[i+3] >= '0' && b[i+3] <= '9') {
            sh->http_code = (uint32_t)((b[i+1]-'0')*100 + (b[i+2]-'0')*10 + (b[i+3]-'0'));
            return;
        }
    }
}

static int http_lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static bool http_header_value(const char *buf, uint32_t end,
                              const char *name, uint32_t *out)
{
    uint32_t nlen = (uint32_t)strlen(name);
    uint32_t i = 0;
    while (i < end)
    {
        uint32_t eol = i;
        while (eol < end && !(buf[eol] == '\r' && eol + 1 < end && buf[eol + 1] == '\n'))
            eol++;
        if (eol + 1 >= end) return false;

        bool match = (eol - i > nlen);
        for (uint32_t k = 0; match && k < nlen; k++)
            if (http_lower((unsigned char)buf[i + k]) != http_lower((unsigned char)name[k]))
                match = false;
        if (match && eol - i > nlen && buf[i + nlen] == ':')
        {
            uint32_t p = i + nlen + 1;
            while (p < eol && (buf[p] == ' ' || buf[p] == '\t')) p++;
            uint32_t v = 0;
            bool any = false;
            while (p < eol && buf[p] >= '0' && buf[p] <= '9')
            {
                v = v * 10u + (uint32_t)(buf[p] - '0');
                p++;
                any = true;
            }
            if (any) { *out = v; return true; }
            return false;
        }
        i = eol + 2;
    }
    return false;
}

static void http_scan_headers(void)
{
    if (http_header_end) return;
    const char *b = (const char*)WIFI_HTTP_BUF_ADDR;
    uint32_t n = sh->http_len;
    for (uint32_t i = 0; i + 3 < n; i++)
    {
        if (b[i] == '\r' && b[i+1] == '\n' && b[i+2] == '\r' && b[i+3] == '\n')
        {
            http_header_end = i + 4;
            uint32_t len = 0;
            if (http_header_value(b, i + 4, "Content-Length", &len))
            {
                http_body_len = len;
                http_have_len = true;
            }
            return;
        }
    }
}

static err_t http_recv_cb(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    (void)arg;
    (void)err;
    if (!p) {
        http_done();
        return ERR_OK;
    }

    tcp_recved(pcb, p->tot_len);

    uint32_t len = sh->http_len;
    if (len < WIFI_HTTP_BUF_SIZE) {
        u16_t space = (u16_t)(WIFI_HTTP_BUF_SIZE - len);
        u16_t want = (p->tot_len < space) ? p->tot_len : space;
        u16_t n = pbuf_copy_partial(p, (uint8_t*)WIFI_HTTP_BUF_ADDR + len, want, 0);
        sh->http_len = len + n;
        // The status line may arrive split across TCP segments.
        if (sh->http_code == 0 && sh->http_len >= 12)
            http_parse_code((const char*)(WIFI_HTTP_BUF_ADDR + 0), sh->http_len);
    }
    pbuf_free(p);

    http_scan_headers();
    if (http_header_end && http_have_len &&
        sh->http_len >= http_header_end + http_body_len) {
        // nginx keeps HTTP/1.1 connections alive; Content-Length tells us when
        // the body is complete even if the server never closes the socket.
        http_done();
        return ERR_OK;
    }

    if (sh->http_len >= WIFI_HTTP_BUF_SIZE) {
        // Buffer full: keep what we have and close the connection.
        http_done();
    }
    return ERR_OK;
}

static void http_err_cb(void *arg, err_t err)
{
    (void)arg;
    (void)err;
    http_pcb = NULL;
    http_active = false;
    sh->http_err = -3;
    __dmb();
    sh->http_state = 3;
}

static err_t http_connected_cb(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK) {
        http_abort(-3);
        return err;
    }

    const char *req_path = http_via_proxy
        ? (const char*)WIFI_HTTP_BUF_ADDR : http_path;
    char req[256];
    int n = snprintf(req, sizeof(req),
        "GET %s HTTP/1.0\r\nHost: %s\r\n"
        "User-Agent: PicoPad\r\nConnection: close\r\n\r\n",
        req_path, http_host);
    if (n <= 0) {
        http_abort(-1);
        return ERR_VAL;
    }

    err_t e = tcp_write(pcb, req, (u16_t)n, TCP_WRITE_FLAG_COPY);
    if (e != ERR_OK) {
        http_abort(-3);
        return e;
    }
    tcp_output(pcb);
    return ERR_OK;
}

static void http_connect_now(void)
{
    http_pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!http_pcb) {
        http_abort(-1);
        return;
    }
    tcp_arg(http_pcb, NULL);
    tcp_err(http_pcb, http_err_cb);
    tcp_recv(http_pcb, http_recv_cb);
    if (tcp_connect(http_pcb, &http_ip, http_port, http_connected_cb) != ERR_OK)
        http_abort(-3);
}

static void http_dns_cb(const char *name, const ip_addr_t *ip, void *arg)
{
    (void)name;
    (void)arg;
    if (!ip) {
        http_abort(-2);
        return;
    }
    http_ip = *ip;
    http_connect_now();
}

static void http_start(const char *url)
{
    if (http_active) {
        // A previous request may have timed out on the launcher side (or the
        // reply was lost). Cancel it and serve the retry instead of failing
        // every subsequent request until the device is rebooted.
        http_abort(-8);
    }

    bool via_proxy = false;
    const char *p;
    if (strncmp(url, "https://", 8) == 0) {
        if (!g_proxy.enabled) {
            sh->http_err = -7;
            __dmb();
            sh->http_state = 3;
            return;
        }
        via_proxy = true;
        p = url + 8;
    } else if (strncmp(url, "http://", 7) == 0) {
        p = url + 7;
    } else {
        sh->http_err = -1;
        __dmb();
        sh->http_state = 3;
        return;
    }

    const char *slash = strchr(p, '/');
    const char *host_end = slash ? slash : p + strlen(p);
    const char *colon = NULL;
    for (const char *q = p; q < host_end; q++)
        if (*q == ':') colon = q;

    int hlen = (int)((colon ? colon : host_end) - p);
    if (hlen <= 0 || hlen >= (int)sizeof(http_host)) {
        sh->http_err = -1;
        __dmb();
        sh->http_state = 3;
        return;
    }
    memcpy(http_host, p, (size_t)hlen);
    http_host[hlen] = 0;

    http_port = HTTP_DEFAULT_PORT;
    if (colon && !via_proxy) {
        int v = atoi(colon + 1);
        if (v > 0 && v <= 65535) http_port = (u16_t)v;
    }

    const char *path = slash ? slash : "/";
    if (via_proxy) {
        // The proxy path is sent from the empty response buffer; the request
        // callback runs before any response bytes can overwrite it.
        char *dst = (char*)WIFI_HTTP_BUF_ADDR;
        int o = 0;
        const char *pre = "/T/";
        while (*pre && o < WIFI_HTTP_BUF_SIZE - 1) dst[o++] = *pre++;
        for (const char *t = g_proxy.token; *t && o < WIFI_HTTP_BUF_SIZE - 1; t++)
            dst[o++] = *t;
        pre = "/https/";
        while (*pre && o < WIFI_HTTP_BUF_SIZE - 1) dst[o++] = *pre++;
        for (int i = 0; i < hlen && o < WIFI_HTTP_BUF_SIZE - 1; i++)
            dst[o++] = http_host[i];
        for (const char *q = path; *q && o < WIFI_HTTP_BUF_SIZE - 1; q++)
            dst[o++] = *q;
        dst[o] = 0;
        http_port = g_proxy.port;
        http_via_proxy = true;
    } else {
        int plen = (int)strlen(path);
        if (plen >= (int)sizeof(http_path)) plen = (int)sizeof(http_path) - 1;
        memcpy(http_path, path, (size_t)plen);
        http_path[plen] = 0;
        http_via_proxy = false;
    }

    sh->http_len = 0;
    sh->http_code = 0;
    sh->http_err = 0;
    http_header_end = 0;
    http_body_len = 0;
    http_have_len = false;
    __dmb();
    sh->http_state = 1;

    http_active = true;
    http_start_ms = to_ms_since_boot(get_absolute_time());

    if (via_proxy) {
        http_ip = g_proxy.ip;
        http_connect_now();
        return;
    }

    if (ip4addr_aton(http_host, &http_ip)) {
        http_connect_now();
        return;
    }

    err_t e = dns_gethostbyname(http_host, &http_ip, http_dns_cb, NULL);
    if (e == ERR_OK) {
        http_connect_now();
    } else if (e != ERR_INPROGRESS) {
        http_abort(-2);
    }
}

// ---------------------------------------------------------------------------
// raw TCP sockets for apps (2 stop-and-wait sockets)
// ---------------------------------------------------------------------------

#define NET_SOCKS WIFI_NET_SOCKETS

static struct tcp_pcb *net_pcb[NET_SOCKS];
static ip_addr_t net_ip[NET_SOCKS];
static char net_host[NET_SOCKS][64];
static u16_t net_port[NET_SOCKS];
static uint32_t net_start_ms[NET_SOCKS];

static void net_fail(int s, int32_t err)
{
    if (net_pcb[s]) {
        tcp_arg(net_pcb[s], NULL);
        tcp_recv(net_pcb[s], NULL);
        tcp_err(net_pcb[s], NULL);
        tcp_abort(net_pcb[s]);
        net_pcb[s] = NULL;
    }
    sh->net_err[s] = err;
    sh->net_events[s] |= 4;
    __dmb();
    sh->net_state[s] = 5;
}

static void net_close(int s)
{
    if (s < 0 || s >= NET_SOCKS) return;
    if (net_pcb[s]) {
        tcp_arg(net_pcb[s], NULL);
        tcp_recv(net_pcb[s], NULL);
        tcp_err(net_pcb[s], NULL);
        tcp_close(net_pcb[s]);
        net_pcb[s] = NULL;
    }
    sh->net_rx_len[s] = 0;
    sh->net_tx_len[s] = 0;
    sh->net_events[s] = 0;
    __dmb();
    sh->net_state[s] = 0;
}

static err_t net_recv_cb(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    int s = (int)(intptr_t)arg;
    (void)err;

    if (!p) {
        tcp_arg(pcb, NULL);
        tcp_recv(pcb, NULL);
        tcp_err(pcb, NULL);
        tcp_close(pcb);
        net_pcb[s] = NULL;
        sh->net_events[s] |= 2;
        __dmb();
        sh->net_state[s] = 4;
        return ERR_OK;
    }

    tcp_recved(pcb, p->tot_len);

    uint32_t len = sh->net_rx_len[s];
    if (len < WIFI_NET_BUF_SIZE) {
        u16_t space = (u16_t)(WIFI_NET_BUF_SIZE - len);
        u16_t want = (p->tot_len < space) ? p->tot_len : space;
        u16_t n = pbuf_copy_partial(p, (uint8_t*)WIFI_NET_RX(s) + len, want, 0);
        sh->net_rx_len[s] = len + n;
    }
    pbuf_free(p);
    return ERR_OK;
}

static void net_err_cb(void *arg, err_t err)
{
    int s = (int)(intptr_t)arg;
    net_pcb[s] = NULL;
    sh->net_err[s] = (int32_t)err;
    sh->net_events[s] |= 4;
    __dmb();
    sh->net_state[s] = 5;
}

static err_t net_connected_cb(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)pcb;
    int s = (int)(intptr_t)arg;
    if (err != ERR_OK) {
        sh->net_err[s] = -3;
        sh->net_events[s] |= 4;
        __dmb();
        sh->net_state[s] = 5;
        return err;
    }
    sh->net_events[s] |= 1;
    __dmb();
    sh->net_state[s] = 3;
    return ERR_OK;
}

static void net_connect_now(int s)
{
    net_pcb[s] = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!net_pcb[s]) {
        net_fail(s, -1);
        return;
    }
    tcp_arg(net_pcb[s], (void*)(intptr_t)s);
    tcp_err(net_pcb[s], net_err_cb);
    tcp_recv(net_pcb[s], net_recv_cb);
    if (tcp_connect(net_pcb[s], &net_ip[s], net_port[s],
                    net_connected_cb) != ERR_OK)
        net_fail(s, -3);
}

static void net_dns_cb(const char *name, const ip_addr_t *ip, void *arg)
{
    (void)name;
    int s = (int)(intptr_t)arg;
    if (!ip) {
        net_fail(s, -2);
        return;
    }
    net_ip[s] = *ip;
    net_connect_now(s);
}

static void net_open(int s, const char *host, u16_t port)
{
    if (s < 0 || s >= NET_SOCKS || !host || !host[0]) return;

    net_close(s);

    strncpy(net_host[s], host, sizeof(net_host[s]) - 1);
    net_host[s][sizeof(net_host[s]) - 1] = 0;
    net_port[s] = port;

    sh->net_err[s] = 0;
    sh->net_events[s] = 0;
    sh->net_rx_len[s] = 0;
    sh->net_tx_len[s] = 0;
    __dmb();
    sh->net_state[s] = 1;
    net_start_ms[s] = to_ms_since_boot(get_absolute_time());

    if (ip4addr_aton(net_host[s], &net_ip[s])) {
        __dmb();
        sh->net_state[s] = 2;
        net_connect_now(s);
        return;
    }

    err_t e = dns_gethostbyname(net_host[s], &net_ip[s], net_dns_cb,
                                (void*)(intptr_t)s);
    if (e == ERR_OK) {
        __dmb();
        sh->net_state[s] = 2;
        net_connect_now(s);
    } else if (e != ERR_INPROGRESS) {
        net_fail(s, -2);
    }
}

static void net_send(int s, uint32_t len)
{
    if (s < 0 || s >= NET_SOCKS) return;
    if (!net_pcb[s] || sh->net_state[s] != 3 ||
        len > WIFI_NET_BUF_SIZE || len > sh->net_tx_len[s]) {
        sh->net_tx_len[s] = 0;
        net_fail(s, -3);
        return;
    }

    err_t e = ERR_OK;
    if (len > 0) {
        e = tcp_write(net_pcb[s], (const void*)WIFI_NET_TX(s),
                      (u16_t)len, TCP_WRITE_FLAG_COPY);
        if (e == ERR_OK) tcp_output(net_pcb[s]);
    }
    sh->net_tx_len[s] = 0;
    __dmb();
    if (e != ERR_OK) net_fail(s, -3);
}

// ---------------------------------------------------------------------------
// protocol
// ---------------------------------------------------------------------------

static uint32_t take_u32(const char **pp)
{
    char *end = NULL;
    uint32_t v = (uint32_t)strtoul(*pp, &end, 10);
    if (end == *pp) return 0;
    *pp = end;
    while (**pp == ' ') (*pp)++;
    return v;
}

static void sta_reconnect(void)
{
    if (g_ssid[0]) {
        cyw43_arch_wifi_connect_async(g_ssid, g_pass, CYW43_AUTH_WPA2_AES_PSK);
        g_connected_once = true;
    }
}

static void handle_line(const char *raw, struct tcp_pcb *pcb)
{
    char line[WIFI_LINE_MAX];
    size_t n = strlen(raw);
    if (n >= sizeof(line)) n = sizeof(line) - 1;
    memcpy(line, raw, n);
    line[n] = 0;

    bool bang = false;
    if (line[0] == '!') {
        bang = true;
        memmove(line, line + 1, strlen(line));
    }

    // Core-0 work (SD, apps, themes, reboot) goes through the RPC bridge.
    if (pcb && line_needs_rpc(line)) {
        conn_t *c = conn_by_pcb(pcb);
        if (c && (!strncmp(line, "FS PUT ", 7) ||
                  !strncmp(line, "THEME PUT ", 10)))
            c->rpc_stream = true;
        (void)rpc_forward(conn_index(pcb), line);
        return;
    }

    if (!strcmp(line, "PING")) {
        reply(pcb, "PONG");
        return;
    }

    if (!strcmp(line, "INFO")) {
        char buf[64];
        snprintf(buf, sizeof(buf), "INFO %s WIFI", MODULE_VERSION);
        reply(pcb, buf);
        reply(pcb, "USB relayed");
        if (wifi_ap_active()) {
            char hb[96];
            snprintf(hb, sizeof(hb), "Hotspot %s %s %d",
                     wifi_ap_ssid(), wifi_ap_ip(), wifi_ap_clients());
            reply(pcb, hb);
        }
        return;
    }

    if (!strcmp(line, "STATUS")) {
        char buf[128];
        int mv = sh->battery_mv;
        int pct = (mv - 3200) * 100 / (4200 - 3200);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        snprintf(buf, sizeof(buf), "STATUS %s %d %d 0 0 %d %s",
                 MODULE_VERSION, mv, pct,
                 (wifi_up() || wifi_ap_active()) ? 1 : 0,
                 wifi_ap_active() ? wifi_ap_ssid() :
                 (g_ssid[0] ? g_ssid : "(default)"));
        reply(pcb, buf);
        return;
    }

    if (!strcmp(line, "APPS")) {
        reply(pcb, "APPS 0");
        reply(pcb, "END");
        return;
    }

    if (!strcmp(line, "THEMES")) {
        reply(pcb, "THEMES 0");
        reply(pcb, "END");
        return;
    }

    if (!strncmp(line, "THEME ", 6)) {
        reply(pcb, "ERR launcher");
        return;
    }

    if (!strcmp(line, "WIFI STATUS") || !strcmp(line, "WIFI")) {
        char buf[96];
        char ip[16];
        wifi_ip(ip, sizeof(ip));
        if (wifi_ap_active())
            snprintf(buf, sizeof(buf), "WIFI hotspot %s %s %d",
                     wifi_ap_ssid(), wifi_ap_ip(), wifi_ap_clients());
        else if (wifi_up())
            snprintf(buf, sizeof(buf), "WIFI connected %s %s %d",
                     g_ssid[0] ? g_ssid : "?", ip, wifi_rssi());
        else
            snprintf(buf, sizeof(buf), "WIFI disconnected");
        reply(pcb, buf);
        return;
    }

    if (!strcmp(line, "WIFI SCAN")) {
        if (scan_running) reply(pcb, "ERR busy");
        else {
            start_scan();
            reply(pcb, "OK scanning");
        }
        return;
    }

    if (!strncmp(line, "WIFI CONNECT ", 13)) {
        if (wifi_ap_active()) {
            reply(pcb, "ERR hotspot");
            return;
        }
        const char *arg = line + 13;
        const char *bar = strchr(arg, '|');
        size_t sl = bar ? (size_t)(bar - arg) : strlen(arg);
        if (sl >= sizeof(g_ssid)) sl = sizeof(g_ssid) - 1;
        memcpy(g_ssid, arg, sl);
        g_ssid[sl] = 0;
        const char *pw = bar ? bar + 1 : "";
        strncpy(g_pass, pw, sizeof(g_pass) - 1);
        g_pass[sizeof(g_pass) - 1] = 0;
        if (!g_ssid[0]) {
            reply(pcb, "ERR ssid");
            return;
        }
        g_link_was_up = false;
        g_cred_published = false;
        cyw43_arch_wifi_connect_async(g_ssid, g_pass, CYW43_AUTH_WPA2_AES_PSK);
        g_connected_once = true;
        status_publish();
        reply(pcb, "OK connecting");
        return;
    }

    if (!strcmp(line, "WIFI CLEAR")) {
        if (wifi_ap_active()) {
            reply(pcb, "ERR hotspot");
            return;
        }
        g_ssid[0] = 0;
        g_pass[0] = 0;
        g_link_was_up = false;
        g_cred_published = false;
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
        status_publish();
        reply(pcb, "OK");
        return;
    }

    if (!strncmp(line, "HOTSPOT START", 13)) {
        if (wifi_ap_active()) {
            reply(pcb, "ERR busy");
            return;
        }
        const char *arg = line + 13;
        while (*arg == ' ') arg++;
        const char *bar = strchr(arg, '|');
        size_t sl = bar ? (size_t)(bar - arg) : strlen(arg);
        if (sl == 0 || sl > 32) {
            reply(pcb, "ERR ssid");
            return;
        }
        char ssid[33];
        memcpy(ssid, arg, sl);
        ssid[sl] = 0;
        const char *pstr = bar ? bar + 1 : "";
        const char *cbar = strchr(pstr, '|');
        int channel = 0;
        char pass[64];
        size_t plen = cbar ? (size_t)(cbar - pstr) : strlen(pstr);
        if (plen > sizeof(pass) - 1) {
            reply(pcb, "ERR pass");
            return;
        }
        if (cbar) {
            const char *cp = cbar + 1;
            if (!*cp) { reply(pcb, "ERR channel"); return; }
            while (*cp) {
                if (*cp < '0' || *cp > '9') { reply(pcb, "ERR channel"); return; }
                channel = channel * 10 + (*cp - '0');
                if (channel > 13) { reply(pcb, "ERR channel"); return; }
                cp++;
            }
            if (channel < 1) { reply(pcb, "ERR channel"); return; }
        }
        memcpy(pass, pstr, plen);
        pass[plen] = 0;
        if (!wifi_ap_start(ssid, pass, (uint8_t)channel)) {
            reply(pcb, "ERR start");
            return;
        }
        status_publish();
        reply(pcb, "OK hotspot 192.168.4.1");
        return;
    }

    if (!strcmp(line, "HOTSPOT STOP")) {
        if (!wifi_ap_active()) {
            reply(pcb, "OK stopped");
            return;
        }
        wifi_ap_stop();
        if (g_ssid[0]) {
            g_link_was_up = false;
            g_cred_published = false;
            cyw43_arch_wifi_connect_async(g_ssid, g_pass, CYW43_AUTH_WPA2_AES_PSK);
            g_connected_once = true;
        }
        status_publish();
        reply(pcb, "OK stopped");
        return;
    }

    if (!strcmp(line, "HOTSPOT STATUS")) {
        char buf[96];
        snprintf(buf, sizeof(buf), "HOTSPOT %u %d %s %s",
                 (unsigned)wifi_ap_state(), wifi_ap_clients(),
                 wifi_ap_active() ? wifi_ap_ip() : "-",
                 wifi_ap_active() ? wifi_ap_ssid() : "");
        reply(pcb, buf);
        return;
    }

    if (!strcmp(line, "LINK STATUS")) {
        char buf[64];
        snprintf(buf, sizeof(buf), "LINK ON %d %d", LINK_PORT, clients_count() ? 1 : 0);
        reply(pcb, buf);
        return;
    }
    if (!strcmp(line, "LINK STOP")) {
        reply(pcb, "OK stopping");
        return;
    }
    if (!strncmp(line, "LINK START", 10)) {
        reply(pcb, "OK 0.0.0.0:2323");
        return;
    }

    if (!strncmp(line, "NET OPEN ", 9)) {
        const char *p = line + 9;
        int s = atoi(p);
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        const char *colon = strchr(p, ':');
        if (!colon || s < 0 || s >= NET_SOCKS) {
            if (s >= 0 && s < NET_SOCKS) net_fail(s, -1);
            return;
        }
        char host[64];
        int hlen = (int)(colon - p);
        if (hlen <= 0 || hlen >= (int)sizeof(host)) {
            net_fail(s, -1);
            return;
        }
        memcpy(host, p, (size_t)hlen);
        host[hlen] = 0;
        int port = atoi(colon + 1);
        if (port <= 0 || port > 65535) port = 80;
        if (!wifi_up()) {
            net_fail(s, -6);
            return;
        }
        net_open(s, host, (u16_t)port);
        return;
    }
    if (!strncmp(line, "NET CLOSE ", 10)) {
        int s = atoi(line + 10);
        net_close(s);
        return;
    }
    if (!strncmp(line, "NET SEND ", 9)) {
        const char *p = line + 9;
        int s = atoi(p);
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        net_send(s, (uint32_t)atoi(p));
        return;
    }

    if (!strncmp(line, "PROXY SET ", 10)) {
        const char *p = line + 10;
        const char *b1 = strchr(p, '|');
        const char *b2 = b1 ? strchr(b1 + 1, '|') : NULL;
        if (!b1 || !b2) { reply(pcb, "ERR args"); return; }
        size_t hl = (size_t)(b1 - p);
        const char *tok = b2 + 1;
        size_t tl = strlen(tok);
        int port = atoi(b1 + 1);
        if (hl == 0 || hl >= 16 || port <= 0 || port > 65535 ||
            tl == 0 || tl >= sizeof(g_proxy.token)) {
            reply(pcb, "ERR args");
            return;
        }
        char host[16];
        memcpy(host, p, hl);
        host[hl] = 0;
        ip_addr_t ip;
        if (!ip4addr_aton(host, &ip)) { reply(pcb, "ERR host"); return; }
        g_proxy.ip = ip;
        g_proxy.port = (uint16_t)port;
        memcpy(g_proxy.token, tok, tl + 1);
        g_proxy.enabled = true;
        reply(pcb, "OK");
        return;
    }

    if (!strcmp(line, "PROXY CLEAR")) {
        g_proxy.enabled = false;
        reply(pcb, "OK");
        return;
    }

    if (!strcmp(line, "HTTP ABORT")) {
        if (http_active) http_abort(-8);
        else {
            sh->http_err = 0;
            __dmb();
            sh->http_state = 0;
        }
        return;
    }

    if (!strncmp(line, "HTTP GET ", 9)) {
        if (!wifi_up()) {
            sh->http_err = -6;
            __dmb();
            sh->http_state = 3;
            return;
        }
        http_start(line + 9);
        return;
    }

    if (!strncmp(line, "HOST SET ", 9)) {
        const char *p = line + 9;
        uint32_t a = take_u32(&p);
        uint32_t l = take_u32(&p);
        uint32_t s = take_u32(&p);
        uint32_t st = take_u32(&p);
        uint32_t m = take_u32(&p);
        uint32_t ca = take_u32(&p);
        uint32_t cb = take_u32(&p);
        if (!a || !l || !s || !st || !m || !ca || !cb) {
            reply(pcb, "ERR args");
            return;
        }
        wifi_web_host_set_html(a, l);
        wifi_web_host_set_snapshot(s, st, m);
        wifi_web_host_set_conns(ca, cb);
        reply(pcb, "OK");
        return;
    }

    if (!strncmp(line, "HOST START", 10)) {
        if (wifi_web_host_active()) {
            reply(pcb, "ERR busy");
            return;
        }
        const char *arg = line + 10;
        while (*arg == ' ') arg++;
        const char *bar = strchr(arg, '|');
        size_t sl = bar ? (size_t)(bar - arg) : strlen(arg);
        if (sl == 0 || sl >= 33) {
            reply(pcb, "ERR ssid");
            return;
        }
        char ssid[33];
        memcpy(ssid, arg, sl);
        ssid[sl] = 0;
        const char *pass = bar ? bar + 1 : "";
        if (wifi_web_host_start(ssid, pass) != 0) {
            if (!wifi_ap_active()) {
                cyw43_arch_enable_sta_mode();
                sta_reconnect();
            }
            status_publish();
            reply(pcb, "ERR start");
            return;
        }
        status_publish();
        reply(pcb, "OK hosting 192.168.4.1");
        return;
    }

    if (!strcmp(line, "HOST STOP")) {
        if (wifi_web_host_active()) {
            wifi_web_host_stop();
            if (!wifi_ap_active()) {
                cyw43_arch_enable_sta_mode();
                sta_reconnect();
            }
            status_publish();
        }
        sh->host_state = 0;
        reply(pcb, "OK stopped");
        return;
    }

    if (!strncmp(line, "HOST KICK ", 10)) {
        wifi_web_host_kick(atoi(line + 10));
        status_publish();
        reply(pcb, "OK kicked");
        return;
    }

    if (!strcmp(line, "HOST STATUS")) {
        char buf[96];
        snprintf(buf, sizeof(buf), "HOST %u %lu %s",
                 (unsigned)sh->host_state, (unsigned long)sh->host_clients,
                 wifi_web_host_active() ? wifi_web_host_ip() : "-");
        reply(pcb, buf);
        return;
    }

    if (!strcmp(line, "HELP") || !strcmp(line, "?")) {
        reply(pcb, "PING | INFO | STATUS | WIFI STATUS");
        reply(pcb, "WIFI SCAN | WIFI CONNECT ssid|pass | WIFI CLEAR");
        reply(pcb, "HOTSPOT START ssid|pass | HOTSPOT STOP | HOTSPOT STATUS");
        reply(pcb, "HOST SET ... | HOST START ssid|pass | HOST STOP | HOST KICK n | HOST STATUS");
        reply(pcb, "FS ... | APPS | THEMES | LAUNCH | REBOOT | BOOTSEL");
        reply(pcb, "LINK STATUS | HELP");
        return;
    }

    if (bang) {
        reply(pcb, "ERR only !LINK / !INFO");
        return;
    }

    reply(pcb, "ERR unknown");
}

// ---------------------------------------------------------------------------
// TCP server
// ---------------------------------------------------------------------------

static conn_t *conn_free(void)
{
    for (int i = 0; i < 2; i++)
        if (!g_conns[i].pcb) return &g_conns[i];
    return NULL;
}

// Process complete lines in a connection buffer. Stops before a line that
// needs the launcher when the reply ring is full, leaving the bytes queued.
static void conn_process_lines(conn_t *c)
{
    if (!c || !c->pcb) return;

    int start = 0;
    int i = 0;
    while (i < c->len) {
        if (c->buf[i] != '\n') { i++; continue; }
        int end = i;
        if (end > start && c->buf[end - 1] == '\r') end--;

        char save = c->buf[end];
        c->buf[end] = 0;
        const char *line = c->buf + start;
        bool need = c->rpc_stream || line_needs_rpc(line);
        if (need && rep_free() == 0) {
            c->buf[end] = save;
            break;                       // retry from the main poll loop
        }
        handle_line(line, c->pcb);
        if (c->rpc_stream && (!strcmp(line, ".") ||
                              !strncmp(line, "FS ABORT", 8)))
            c->rpc_stream = false;
        c->buf[end] = save;
        start = i + 1;
        i++;
    }

    if (start > 0) {
        memmove(c->buf, c->buf + start, (size_t)(c->len - start));
        c->len -= start;
    }
    if (c->len >= (int)sizeof(c->buf) - 1) c->len = 0;   // runaway line
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    conn_t *c = (conn_t *)arg;
    (void)err;
    if (!p) {
        int ci = conn_index(pcb);
        if (ci >= 0) {
            char abort[32];
            snprintf(abort, sizeof(abort), "#C %d FS ABORT", ci);
            (void)ring_push(abort);
        }
        tcp_close(pcb);
        if (c) { c->pcb = NULL; c->len = 0; c->rpc_stream = false; }
        return ERR_OK;
    }
    if (!c || !c->pcb) {
        pbuf_free(p);
        return ERR_OK;
    }

    // Never copy a partial pbuf: hold it and let lwIP retry later. This is
    // the backpressure that stops a fast upload from overrunning the ring.
    u16_t space = (u16_t)(sizeof(c->buf) - 1 - c->len);
    if (p->tot_len > space) return ERR_MEM;

    u16_t copied = pbuf_copy_partial(p, c->buf + c->len, p->tot_len, 0);
    c->len += copied;
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    c->buf[c->len] = 0;
    conn_process_lines(c);
    return ERR_OK;
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    (void)err;
    conn_t *c = conn_free();
    if (!c) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    c->pcb = pcb;
    c->len = 0;
    c->rpc_stream = false;
    tcp_arg(pcb, c);
    tcp_recv(pcb, on_recv);
    tcp_nagle_disable(pcb);
    tcp_send(pcb, "PICOPAD COMPANION");
    return ERR_OK;
}

static void on_error(void *arg, err_t err)
{
    (void)err;
    conn_t *c = (conn_t *)arg;
    if (c) {
        int ci = conn_index(c->pcb);
        if (ci >= 0) {
            char abort[32];
            snprintf(abort, sizeof(abort), "#C %d FS ABORT", ci);
            (void)ring_push(abort);
        }
        c->pcb = NULL;
        c->len = 0;
        c->rpc_stream = false;
    }
}

static void drain_conns(void)
{
    for (int i = 0; i < 2; i++)
        if (g_conns[i].pcb) conn_process_lines(&g_conns[i]);
}

static void server_start(void)
{
    g_listen = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (!g_listen) return;
    if (tcp_bind(g_listen, IP_ANY_TYPE, LINK_PORT) != ERR_OK) return;
    g_listen = tcp_listen_with_backlog(g_listen, 2);
    if (!g_listen) return;
    tcp_accept(g_listen, on_accept);
}

static void server_stop(void)
{
    if (g_listen) {
        tcp_close(g_listen);
        g_listen = NULL;
    }
    for (int i = 0; i < 2; i++) {
        if (g_conns[i].pcb) {
            tcp_arg(g_conns[i].pcb, NULL);
            tcp_recv(g_conns[i].pcb, NULL);
            tcp_close(g_conns[i].pcb);
            g_conns[i].pcb = NULL;
            g_conns[i].len = 0;
        }
    }
}

// ---------------------------------------------------------------------------
// park / shutdown
// ---------------------------------------------------------------------------

// This runs while core 0 erases or programs flash. It must not fetch from
// flash, so it lives in RAM (.__time_critical, copied in module_startup).
static __attribute__((noinline, used)) void __not_in_flash_func(wifi_park_loop)(void)
{
    while (sh->pause_req) tight_loop_contents();
    __dmb();
}

static void wifi_park(void)
{
    // Stop the radio IRQ and all interrupts before entering the RAM loop.
    irq_set_enabled(IO_IRQ_BANK0, false);
    __asm volatile("cpsid i" ::: "memory");
    sh->paused = 1;
    __dmb();

    wifi_park_loop();

    sh->paused = 0;
    __dmb();
    __asm volatile("cpsie i" ::: "memory");
    irq_set_enabled(IO_IRQ_BANK0, true);
}

// ---------------------------------------------------------------------------
// command ring (core 0 -> module)
// ---------------------------------------------------------------------------

static void process_commands(void)
{
    while (sh->cmd_tail != sh->cmd_head) {
        uint32_t tail = sh->cmd_tail;
        char line[WIFI_LINE_MAX];
        strncpy(line, sh->cmd[tail & (WIFI_CMD_SLOTS - 1)], WIFI_LINE_MAX - 1);
        line[WIFI_LINE_MAX - 1] = 0;

        // Launcher -> TCP reply. Keep the ring entry until the TCP send buffer
        // can take the line, so a long listing is paced instead of dropped.
        if (line[0] == '#' && line[1] == 'R' && line[2] == ' ') {
            int conn = atoi(line + 3);
            const char *msg = strchr(line + 3, ' ');
            if (msg) msg++;
            if (conn >= 0 && conn < 2 && g_conns[conn].pcb && msg) {
                size_t n = strlen(msg);
                if (tcp_sndbuf(g_conns[conn].pcb) < (u16_t)(n + 2))
                    return;                  // retry next poll
                tcp_send(g_conns[conn].pcb, msg);
                if (!strncmp(msg, "ERR", 3)) g_conns[conn].rpc_stream = false;
            }
            __dmb();
            sh->cmd_tail = tail + 1;
            continue;
        }

        __dmb();
        sh->cmd_tail = tail + 1;
        handle_line(line, NULL);
    }
}

// ---------------------------------------------------------------------------
// entry
// ---------------------------------------------------------------------------

// Naked entry: point core 1 at the module's own vector table before any C
// code runs. If the module faults later, it must never fall into the
// launcher's fault handler (that shares the display/font state).
__attribute__((naked, noreturn)) void wifi_module_entry(void)
{
    __asm volatile(
        "ldr r0, =0xE000ED08\n"   // SCB->VTOR
        "ldr r1, =0x10000100\n"   // module's flash vector table
        "str r1, [r0]\n"
        "ldr r1, =wifi_module_start\n"
        "bx r1\n"
    );
}

extern uint32_t ram_vector_table[];
extern void __unhandled_user_irq(void);

static __attribute__((noinline, used)) void __not_in_flash_func(irq_safe_stub)(void)
{
    uint32_t ipsr;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    uint32_t irq = ipsr - 16u;
    if (irq < 32u) {
        WIFI_SHARED->fault_cfsr = irq;      // remember which one fired
        WIFI_SHARED->fault_hfsr = 1;
        *(volatile uint32_t*)0xE000E280u = 1u << irq; // clear pending
        *(volatile uint32_t*)0xE000E180u = 1u << irq; // disable IRQ
    }
}

static void install_unhandled_fallback(void)
{
    uint32_t unhandled = (uint32_t)&__unhandled_user_irq;
    for (int i = 16; i < 48; i++) {
        if (ram_vector_table[i] == unhandled)
            ram_vector_table[i] = (uint32_t)&irq_safe_stub;
    }
}

// All panic() calls land here. Keep the first 8 characters of the message so
// the launcher can display them without a console.
void wifi_panic(const char *fmt, ...)
{
    WIFI_SHARED->fault_cfsr = (uint32_t)fmt;
    WIFI_SHARED->fault_hfsr = (uint32_t)__builtin_return_address(0);
    uint32_t st = WIFI_SHARED->stage & 0xFFFFu;
    WIFI_SHARED->stage = 0x80000000u | st;
    for (;;) tight_loop_contents();
}

// C assert() goes straight to __assert_func -> _exit, bypassing panic().
// Capture the failed expression instead.
void __assert_func(const char *file, int line, const char *func, const char *expr)
{
    (void)file; (void)func;
    WIFI_SHARED->fault_cfsr = (uint32_t)expr;
    WIFI_SHARED->fault_hfsr = (uint32_t)line;
    uint32_t st = WIFI_SHARED->stage & 0xFFFFu;
    WIFI_SHARED->stage = 0x80000000u | st;
    for (;;) tight_loop_contents();
}

// Last-resort exit path (assert/abort). Mark it clearly.
void _exit(int status)
{
    (void)status;
    WIFI_SHARED->fault_cfsr = 0x54495845u;   // "EXIT"
    WIFI_SHARED->fault_hfsr = (uint32_t)__builtin_return_address(0);
    uint32_t st = WIFI_SHARED->stage & 0xFFFFu;
    WIFI_SHARED->stage = 0x80000000u | st;
    for (;;) tight_loop_contents();
}

// lwIP assertion: keep the first 8 characters so the launcher can show them
// even though the module has no console.
void wifi_lwip_assert(const char *msg)
{
    WIFI_SHARED->fault_cfsr = (uint32_t)msg;
    WIFI_SHARED->fault_hfsr = (uint32_t)__builtin_return_address(0);
    uint32_t st = WIFI_SHARED->stage & 0xFFFFu;
    WIFI_SHARED->stage = 0x80000000u | st;
    for (;;) tight_loop_contents();
}

static void __attribute__((used, noinline)) wifi_fault_c(uint32_t *frame);

// Naked so MSP still points at the exception frame (r0..r3, r12, lr, pc, xpsr).
__attribute__((naked)) static void wifi_fault(void)
{
    __asm volatile("mrs r0, msp\n"
                   "ldr r1, =wifi_fault_c\n"
                   "bx r1\n");
}

static void __attribute__((used, noinline)) wifi_fault_c(uint32_t *frame)
{
    uint32_t st = WIFI_SHARED->stage & 0xFFFFu;

    // __unhandled_user_irq puts the IRQ number in r0 before the bkpt, and
    // the exception frame still has it. Fall back to IABR if that is not a
    // plausible IRQ number.
    WIFI_SHARED->fault_cfsr = frame[6];    // stacked PC (where it died)
    WIFI_SHARED->fault_hfsr = *(volatile uint32_t*)0xE000E300u; // active IRQs
    WIFI_SHARED->stage = 0x80000000u | st;
    for (;;) tight_loop_contents();
}

void wifi_module_start(void)
{
    // Mark "started" before touching .data/.bss so a very early fault is
    // visible to the launcher instead of showing random RAM.
    WIFI_SHARED->stage = 1;
    WIFI_SHARED->magic = WIFI_HDR_MAGIC;
    WIFI_SHARED->version = 0x010501u;   // 1.5.1
    WIFI_SHARED->fault_cfsr = 0;
    WIFI_SHARED->fault_hfsr = 0;
    __dmb();

    module_startup();

    // Pieces of the pico-sdk runtime init that matter on a secondary core.
    runtime_init_spin_locks_reset();

    // The RAM vector table is live now; catch faults from the radio init.
    ram_vector_table[3] = (uint32_t)wifi_fault;   // HardFault
    WIFI_SHARED->stage = 2;

    sh->ready = 0;
    sh->stopped = 0;
    sh->paused = 0;
    sh->shutdown_req = 0;
    sh->cmd_head = sh->cmd_tail = 0;
    sh->rep_head = sh->rep_tail = 0;
    sh->http_state = 0;
    sh->http_len = 0;
    sh->http_code = 0;
    sh->http_err = 0;
    sh->net_features = 0;
    sh->host_features = WIFI_HOST_FEATURE_HOST | WIFI_HOST_FEATURE_GAME;
    sh->host_state = 0;
    sh->host_clients = 0;
    sh->host_snap_seq = 0;
    sh->host_snap_ack = 0;
    sh->host_snap_len = 0;
    sh->host_snap_addr = 0;
    sh->host_snap_stride = 0;
    sh->host_snap_max = 0;
    sh->host_in_head = sh->host_in_tail = 0;
    sh->host_ev_head = sh->host_ev_tail = 0;
    sh->host_html_addr = 0;
    sh->host_html_len = 0;
    sh->host_ip[0] = 0;
    sh->host_ssid[0] = 0;

    sh->ap_state = 0;
    sh->ap_up = 0;
    sh->ap_clients = 0;
    sh->ap_ip[0] = 0;
    sh->ap_ssid[0] = 0;
    sh->cred_seq = 0;
    sh->cred_ack = 0;
    sh->cred_ssid[0] = 0;
    sh->cred_pass[0] = 0;
    for (int i = 0; i < NET_SOCKS; i++) {
        sh->net_state[i] = 0;
        sh->net_err[i] = 0;
        sh->net_rx_len[i] = 0;
        sh->net_tx_len[i] = 0;
        sh->net_events[i] = 0;
        net_pcb[i] = NULL;
    }
    __dmb();

    sh->stage = 3;
    // The launcher never ran the pico-sdk runtime init, so PIO/DMA may still
    // be held in reset. Give the radio driver working peripherals first.
    reset_block(RESETS_RESET_PIO0_BITS | RESETS_RESET_PIO1_BITS | RESETS_RESET_DMA_BITS);
    unreset_block_wait(RESETS_RESET_PIO0_BITS | RESETS_RESET_PIO1_BITS | RESETS_RESET_DMA_BITS);
    sh->stage = 4;
    if (cyw43_arch_init()) {
        sh->stage = 90;
        strncpy((char *)sh->state, "init failed", sizeof(sh->state) - 1);
        // Leave ready = 0 so the launcher reports the radio failure instead
        // of pretending the module is usable.
        sh->ready = 0;
        __dmb();
        for (;;) {
            if (sh->shutdown_req) { sh->stopped = 1; return; }
            tight_loop_contents();
        }
    }

    // Any IRQ still pointing at the SDK's bkpt handler would escalate to a
    // HardFault on the first interrupt. Disable those instead of dying.
    install_unhandled_fallback();

    // TCP first, then the STA interface, so a fault tells us which call it is.
    sh->stage = 5;              // server_start()
    server_start();
    wifi_web_start();
    wifi_mdns_start();
    wifi_dns_start();
    netif_set_hostname(&cyw43_state.netif[CYW43_ITF_STA], "picopad");

    sh->stage = 6;              // cyw43_arch_enable_sta_mode()
    cyw43_arch_enable_sta_mode();

    sh->stage = 7;              // both done; about to report ready
    sh->net_features = WIFI_NET_FEATURE_SOCKETS;
    sh->ap_features = WIFI_AP_FEATURE_CHANNEL;
    sh->ready = 1;
    __dmb();
    status_publish();

    uint32_t last_status = 0;

    for (;;) {
        cyw43_arch_poll();
        // Fallback: some CYW43 builds drop the final scan callback. The
        // driver clears wifi_scan_state when the scan is really finished.
        if (scan_running && !cyw43_wifi_scan_active(&cyw43_state)) {
            scan_running = false;
            scan_done = true;
        }

        if (sh->pause_req) wifi_park();

        if (sh->shutdown_req) {
            if (http_active) http_abort(-7);
            for (int i = 0; i < NET_SOCKS; i++) net_close(i);
            if (wifi_web_host_active()) wifi_web_host_stop();
            if (wifi_ap_active()) wifi_ap_stop();
            wifi_web_stop();
            wifi_mdns_stop();
            wifi_dns_stop();
            server_stop();
            cyw43_arch_deinit();
            sh->ready = 0;
            sh->stopped = 1;
            return;
        }

        process_commands();
        drain_conns();
        wifi_web_poll();
        wifi_mdns_poll();
        cred_publish_if_needed();

        if (scan_done) {
            scan_done = false;
            publish_scan_results();
            status_publish();
        }

        uint32_t now = to_ms_since_boot(get_absolute_time());
        if (http_active && (uint32_t)(now - http_start_ms) > HTTP_TIMEOUT_MS)
            http_abort(-4);
        for (int i = 0; i < NET_SOCKS; i++) {
            uint32_t st = sh->net_state[i];
            if ((st == 1 || st == 2) &&
                (uint32_t)(now - net_start_ms[i]) > 10000u)
                net_fail(i, -4);
        }
        if (now - last_status >= 500) {
            last_status = now;
            status_publish();
        }
    }
}

// Never called: the launcher starts wifi_module_entry() directly. crt0 is
// linked only for the vector table, so it needs a main to satisfy the linker.
int main(void)
{
    for (;;) tight_loop_contents();
}
