// ****************************************************************************
//
//            PicoDeck WiFi module — HTTP + WebSocket server
//
//   The native port-80 server. It serves the status page/API when idle and,
//   when an app asks, the game page plus a three-slot WebSocket game host.
//   The AP is the native hotspot (wifi_ap.c); this file only moves bytes.
//
//   App side (see apps_sdk/app_api.c):
//     host_snap_seq / host_snap_addr / host_snap_stride   snapshots to broadcast
//     host_in / host_in_head                             client input frames
//     host_ev / host_ev_head                             connect / disconnect
//
// ****************************************************************************

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdbool.h>

#include "pico.h"
#include "pico/stdlib.h"
#include "pico/time.h"
#include "hardware/sync.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"
#include "lwip/ip4_addr.h"
#include "lwip/pbuf.h"
#include "lwip/netif.h"

#include "wifi_ap.h"
#include "wifi_web.h"

#define HOST_PORT        80
#define HOST_MAX_CONN    4
#define WEB_STATUS_CONNS 1
#define WEB_MAX_CONNS    HOST_MAX_CONN
#define WEB_BODY_MAX     192
#define HOST_REQ_MAX     1024
#define HOST_FRAME_MAX   128
#define HOST_WS_GUID     "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

#define HOST_EV_CONNECT    1
#define HOST_EV_DISCONNECT 2

#define HOST_CLOSE_NONE    0
#define HOST_CLOSE_KICKED  1
#define HOST_CLOSE_FULL    2

#define HOST_SLOTS         3
#define HOST_BANS          4

typedef struct {
    struct tcp_pcb *pcb;
    uint8_t  used;
    uint8_t  ws;
    uint8_t  slot;
    uint8_t  close_reason;
    char     ip[16];

    // HTTP request (also used while the WebSocket handshake is parsed).
    // Never live at the same time as the WebSocket frame buffer, so share it.
    union {
        char     req[HOST_REQ_MAX];
        char     rbuf[HOST_FRAME_MAX];
    };
    uint16_t req_len;
    uint16_t rlen;

    // One logical outbound message at a time.
    uint8_t  mode;          // 0 none, 1 websocket frame, 2 http response
    const uint8_t *src;
    uint32_t len;
    uint32_t off;
    uint8_t  hdr[144];      // websocket header or HTTP response header
    uint16_t hlen;
    uint16_t hoff;
    uint32_t snap_seq;
    char     body[WEB_BODY_MAX];
} host_conn_t;

_Static_assert(WIFI_HOST_CONN_HDR + sizeof(host_conn_t) * HOST_MAX_CONN <= WIFI_HOST_CONN_BYTES,
               "host connection table does not fit in app memory");

static wifi_shared_t *const sh = WIFI_SHARED;

static bool host_active;
static bool host_owns_ap;      // host started the hotspot (vs. reusing the launcher's)
static uint32_t html_addr;
static uint32_t html_len;
static uint32_t snap_addr;
static uint32_t snap_stride;
static uint32_t snap_max;

static host_conn_t status_conns[WEB_STATUS_CONNS];
static host_conn_t *conns = status_conns;
static int conns_max = WEB_STATUS_CONNS;
static uint32_t conns_bytes;
static uint32_t conn_hdr_addr;  // magic/generation header inside the app table
static struct tcp_pcb *conn_pcbs[WEB_MAX_CONNS];
static struct tcp_pcb *host_listen;
static bool game_mode;
static uint32_t last_status;

static uint32_t ban_ip[HOST_BANS];
static uint32_t ban_until[HOST_BANS];

static void host_abort(void);
int wifi_web_clients(void);

// ---------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------

static uint32_t now_ms(void)
{
    return to_ms_since_boot(get_absolute_time());
}

static bool slot_in_use(int slot)
{
    for (int i = 0; i < conns_max; i++)
        if (conns[i].used && conns[i].ws && conns[i].slot == slot)
            return true;
    return false;
}

static uint32_t client_mask(void)
{
    uint32_t m = 0;
    for (int i = 0; i < conns_max; i++)
        if (conns[i].used && conns[i].ws && conns[i].slot < HOST_SLOTS)
            m |= 1u << conns[i].slot;
    return m;
}

static bool ip_banned(uint32_t ip)
{
    uint32_t now = now_ms();
    for (int i = 0; i < HOST_BANS; i++) {
        if (ban_ip[i] == ip && (int32_t)(ban_until[i] - now) > 0)
            return true;
    }
    return false;
}

static void ip_ban(uint32_t ip)
{
    int slot = 0;
    for (int i = 0; i < HOST_BANS; i++) {
        if ((int32_t)(ban_until[i] - now_ms()) <= 0) { slot = i; break; }
    }
    ban_ip[slot] = ip;
    ban_until[slot] = now_ms() + 60000u;
}

static void push_event(uint8_t type, uint8_t slot, const char *ip)
{
    uint32_t head = sh->host_ev_head;
    uint32_t tail = sh->host_ev_tail;
    if (head - tail >= WIFI_HOST_EV_SLOTS) return;
    wifi_host_ev_t *e = &sh->host_ev[head % WIFI_HOST_EV_SLOTS];
    e->type = type;
    e->slot = slot;
    strncpy(e->ip, ip ? ip : "", sizeof(e->ip) - 1);
    e->ip[sizeof(e->ip) - 1] = 0;
    __dmb();
    sh->host_ev_head = head + 1;
}

static void push_input(uint8_t slot, const char *text, uint16_t len)
{
    if (len > WIFI_HOST_IN_MAX) return;
    uint32_t head = sh->host_in_head;
    uint32_t tail = sh->host_in_tail;
    if (head - tail >= WIFI_HOST_IN_SLOTS) return;   // input is disposable
    wifi_host_in_t *e = &sh->host_in[head & (WIFI_HOST_IN_SLOTS - 1)];
    e->slot = slot;
    e->len = (uint8_t)len;
    memcpy(e->data, text, len);
    e->data[len] = 0;
    __dmb();
    sh->host_in_head = head + 1;
}

static int ws_header(uint8_t *h, uint32_t len)
{
    h[0] = 0x81;                 // FIN + text
    if (len < 126) {
        h[1] = (uint8_t)len;
        return 2;
    }
    if (len < 65536) {
        h[1] = 126;
        h[2] = (uint8_t)(len >> 8);
        h[3] = (uint8_t)len;
        return 4;
    }
    h[1] = 127;
    for (int i = 0; i < 8; i++) h[2 + i] = (uint8_t)(len >> (56 - 8 * i));
    return 10;
}

static void ws_send_text(host_conn_t *c, const char *text)
{
    if (!c->pcb || c->pcb->state == CLOSED) return;
    uint32_t n = (uint32_t)strlen(text);
    uint8_t hdr[10];
    int hl = ws_header(hdr, n);
    if (tcp_sndbuf(c->pcb) < n + hl) {
        tcp_output(c->pcb);
        if (tcp_sndbuf(c->pcb) < n + hl) return;   // best effort
    }
    tcp_write(c->pcb, hdr, (u16_t)hl, TCP_WRITE_FLAG_COPY);
    tcp_write(c->pcb, text, (u16_t)n, TCP_WRITE_FLAG_COPY);
    tcp_output(c->pcb);
}

// ---------------------------------------------------------------------------
// SHA-1 + base64 (WebSocket handshake)
// ---------------------------------------------------------------------------

typedef struct {
    uint32_t h[5];
    uint64_t bytes;
    uint8_t  buf[64];
    uint32_t buflen;
} sha1_ctx;

static uint32_t rol32(uint32_t x, int n)
{
    return (x << n) | (x >> (32 - n));
}

static void sha1_block(sha1_ctx *c, const uint8_t *p)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = c->h[0], b = c->h[1], d = c->h[2], e = c->h[3], f = c->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t t, k;
        if (i < 20)      { t = (b & d) | ((~b) & e); k = 0x5A827999u; }
        else if (i < 40) { t = b ^ d ^ e;            k = 0x6ED9EBA1u; }
        else if (i < 60) { t = (b & d) | (b & e) | (d & e); k = 0x8F1BBCDCu; }
        else             { t = b ^ d ^ e;            k = 0xCA62C1D6u; }
        uint32_t tmp = rol32(a, 5) + t + f + k + w[i];
        f = e; e = d; d = rol32(b, 30); b = a; a = tmp;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += d; c->h[3] += e; c->h[4] += f;
}

static void sha1_init(sha1_ctx *c)
{
    c->h[0] = 0x67452301u; c->h[1] = 0xEFCDAB89u; c->h[2] = 0x98BADCFEu;
    c->h[3] = 0x10325476u; c->h[4] = 0xC3D2E1F0u;
    c->bytes = 0; c->buflen = 0;
}

static void sha1_update(sha1_ctx *c, const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    c->bytes += len;
    while (len) {
        uint32_t n = 64 - c->buflen;
        if (n > len) n = len;
        memcpy(c->buf + c->buflen, p, n);
        c->buflen += n; p += n; len -= n;
        if (c->buflen == 64) {
            sha1_block(c, c->buf);
            c->buflen = 0;
        }
    }
}

static void sha1_final(sha1_ctx *c, uint8_t out[20])
{
    uint64_t bits = c->bytes * 8;
    uint8_t pad = 0x80;
    sha1_update(c, &pad, 1);
    uint8_t zero = 0;
    while (c->buflen != 56) sha1_update(c, &zero, 1);
    uint8_t lenbuf[8];
    for (int i = 0; i < 8; i++) lenbuf[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha1_update(c, lenbuf, 8);
    for (int i = 0; i < 5; i++) {
        out[i * 4 + 0] = (uint8_t)(c->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)c->h[i];
    }
}

static void base64(const uint8_t *in, uint32_t len, char *out)
{
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint32_t i = 0, o = 0;
    while (i + 2 < len) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = tbl[(v >> 6) & 63];
        out[o++] = tbl[v & 63];
        i += 3;
    }
    if (i < len) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < len) v |= (uint32_t)in[i + 1] << 8;
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = (i + 1 < len) ? tbl[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = 0;
}

static const char PAGE[] =
"<!doctype html><html><head><meta charset=\"utf-8\">"
"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
"<title>PicoDeck</title><style>"
"body{font-family:system-ui,sans-serif;background:#101014;color:#eee;margin:0;padding:24px}"
"main{max-width:640px;margin:auto}h1{font-size:24px;margin:0 0 16px}"
".card{background:#1b1b22;border:1px solid #333;border-radius:12px;padding:16px;margin:12px 0}"
".k{color:#888;font-size:12px;text-transform:uppercase;letter-spacing:.08em}"
".v{font-size:18px;margin-top:2px}a{color:#6cf}"
"</style></head><body><main>"
"<h1>PicoDeck</h1><div class=\"card\">"
"<div class=\"k\">WiFi</div><div class=\"v\" id=\"wifi\">...</div>"
"<div class=\"k\" style=\"margin-top:12px\">Hotspot</div><div class=\"v\" id=\"ap\">...</div>"
"<div class=\"k\" style=\"margin-top:12px\">Battery</div><div class=\"v\" id=\"bat\">...</div>"
"</div>"
"<div class=\"card\"><div class=\"k\">Companion</div>"
"<div class=\"v\">TCP 2323 &middot; <a href=\"/api/status\">API</a></div>"
"<p>Uploads and file management use the companion app on port 2323.</p></div>"
"</main><script>"
"async function tick(){try{const r=await fetch('/api/status');const j=await r.json();"
"wifi.textContent=j.wifi||'no link';ap.textContent=j.ap||'off';"
"bat.textContent=(j.battery_mv||0)+' mV';}catch(e){}}"
"tick();setInterval(tick,2000);"
"try{const ws=new WebSocket((location.protocol==='https:'?'wss://':'ws://')+location.host+'/ws');"
"ws.onmessage=e=>{try{const j=JSON.parse(e.data);if(j.type==='status'){wifi.textContent=j.wifi;ap.textContent=j.ap;bat.textContent=j.battery_mv+' mV';}}catch(_){}};}catch(e){}"
"</script></body></html>";


static void status_json(char *out, int max)
{
    char ip[16];
    ip[0] = 0;
    const char *wifi = "disconnected";
    if (wifi_ap_active()) {
        wifi = "hotspot";
        snprintf(ip, sizeof(ip), "%s", wifi_ap_ip());
    } else if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) == CYW43_LINK_UP) {
        wifi = "connected";
        const ip4_addr_t *a = netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]);
        if (a) snprintf(ip, sizeof(ip), "%s", ip4addr_ntoa(a));
    }

    char ap[40];
    if (wifi_ap_active())
        snprintf(ap, sizeof(ap), "%s %s", wifi_ap_ssid(), wifi_ap_ip());
    else
        strcpy(ap, "off");

    snprintf(out, max,
        "{\"type\":\"status\",\"wifi\":\"%s\",\"ip\":\"%s\","
        "\"ap\":\"%s\",\"ap_clients\":%d,\"battery_mv\":%ld,"
        "\"clients\":%d,\"ws\":%d}",
        wifi, ip, ap, wifi_ap_clients(),
        (long)WIFI_SHARED->battery_mv, 0, wifi_web_clients());
}


// ---------------------------------------------------------------------------
// HTTP request parsing
// ---------------------------------------------------------------------------

static bool header_value(char *req, const char *name, char *out, int max)
{
    size_t nlen = strlen(name);
    char *p = strstr(req, "\r\n");
    if (!p) return false;
    p += 2;
    while (*p) {
        char *eol = strstr(p, "\r\n");
        if (!eol) break;
        if ((size_t)(eol - p) > nlen && p[nlen] == ':' &&
            strncasecmp(p, name, nlen) == 0) {
            char *v = p + nlen + 1;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            char *end = eol;
            while (end > v && (end[-1] == ' ' || end[-1] == '\t')) end--;
            int n = (int)(end - v);
            if (n > max - 1) n = max - 1;
            memcpy(out, v, (size_t)n);
            out[n] = 0;
            return true;
        }
        p = eol + 2;
    }
    return false;
}

static void conn_close(host_conn_t *c);

static void conn_send_close_reason(host_conn_t *c)
{
    if (c->close_reason == HOST_CLOSE_KICKED)
        ws_send_text(c, "{\"t\":\"kicked\"}");
    else if (c->close_reason == HOST_CLOSE_FULL)
        ws_send_text(c, "{\"t\":\"full\"}");
    c->close_reason = HOST_CLOSE_NONE;
}

static int conn_alloc(void)
{
    if (!conns) return -1;
    for (int i = 0; i < conns_max; i++) {
        if (!conns[i].used) {
            memset(&conns[i], 0, sizeof(conns[i]));
            conns[i].used = 1;
            conns[i].snap_seq = 0xFFFFFFFFu;
            conn_pcbs[i] = NULL;
            return i;
        }
    }
    return -1;
}

static void conn_close(host_conn_t *c)
{
    int slot = c->slot;
    bool was_ws = c->ws;
    char ip[16];
    strcpy(ip, c->ip);

    struct tcp_pcb *pcb = c->pcb;
    c->pcb = NULL;
    c->mode = 0;
    c->src = NULL;
    int ci = (int)(c - conns);
    if (ci >= 0 && ci < HOST_MAX_CONN && conn_pcbs[ci] == pcb)
        conn_pcbs[ci] = NULL;
    if (pcb) {
        tcp_arg(pcb, NULL);
        tcp_recv(pcb, NULL);
        tcp_err(pcb, NULL);
        if (tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
    }
    c->used = 0;
    c->ws = 0;
    c->slot = 0;
    c->req_len = 0;
    c->rlen = 0;

    if (was_ws && game_mode && slot < HOST_SLOTS) {
        push_event(HOST_EV_DISCONNECT, (uint8_t)slot, ip);
        __dmb();
        sh->host_clients = client_mask();
    }
}

// ---------------------------------------------------------------------------
// WebSocket
// ---------------------------------------------------------------------------

static void ws_handshake(host_conn_t *c)
{
    char keybuf[64];
    if (!header_value(c->req, "Sec-WebSocket-Key", keybuf, sizeof(keybuf)) ||
        !keybuf[0]) { conn_close(c); return; }
    char *key = keybuf;

    char input[96];
    int n = snprintf(input, sizeof(input), "%s%s", key, HOST_WS_GUID);
    if (n <= 0 || n >= (int)sizeof(input)) { conn_close(c); return; }

    sha1_ctx ctx;
    uint8_t dig[20];
    sha1_init(&ctx);
    sha1_update(&ctx, input, (uint32_t)strlen(input));
    sha1_final(&ctx, dig);

    char acc[32];
    base64(dig, 20, acc);

    char resp[160];
    int rn = snprintf(resp, sizeof(resp),
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %s\r\n\r\n", acc);
    if (rn > 0) {
        tcp_write(c->pcb, resp, (u16_t)rn, TCP_WRITE_FLAG_COPY);
        tcp_output(c->pcb);
    }

    if (!game_mode) {
        c->ws = 1;
        c->slot = 0xFF;
        c->snap_seq = 0xFFFFFFFFu;
        status_json(c->body, sizeof(c->body));
        ws_send_text(c, c->body);
        return;
    }

    ip4_addr_t *ra = ip_2_ip4(&c->pcb->remote_ip);
    uint32_t raw = ra ? ra->addr : 0;

    if (ip_banned(raw)) {
        ws_send_text(c, "{\"t\":\"kicked\"}");
        conn_close(c);
        return;
    }

    int slot = -1;
    for (int i = 0; i < HOST_SLOTS; i++) {
        if (!slot_in_use(i)) { slot = i; break; }
    }
    if (slot < 0) {
        ws_send_text(c, "{\"t\":\"full\"}");
        conn_close(c);
        return;
    }

    c->ws = 1;
    c->slot = (uint8_t)slot;
    c->snap_seq = 0xFFFFFFFFu;

    char hello[32];
    snprintf(hello, sizeof(hello), "{\"t\":\"you\",\"you\":%d}", slot);
    ws_send_text(c, hello);

    push_event(HOST_EV_CONNECT, (uint8_t)slot, c->ip);
    __dmb();
    sh->host_clients = client_mask();
}

static void ws_handle_frame(host_conn_t *c, uint8_t opcode, const uint8_t *data, uint32_t len)
{
    if (opcode == 8) {                 // close
        conn_close(c);
        return;
    }
    if (opcode == 9) {                 // ping -> pong (empty)
        static const uint8_t pong[2] = { 0x8A, 0x00 };
        tcp_write(c->pcb, pong, 2, TCP_WRITE_FLAG_COPY);
        tcp_output(c->pcb);
        return;
    }
    if (opcode == 1 && len > 0) {
        if (game_mode && c->slot < HOST_SLOTS)
            push_input(c->slot, (const char *)data, (uint16_t)len);
        else if (!game_mode && strstr((const char *)data, "status")) {
            status_json(c->body, sizeof(c->body));
            ws_send_text(c, c->body);
        }
    }
}

static void ws_consume(host_conn_t *c)
{
    while (c->rlen >= 2) {
        const uint8_t *b = (const uint8_t *)c->rbuf;
        uint8_t opcode = b[0] & 15;
        bool masked = (b[1] & 128) != 0;
        uint32_t len = b[1] & 127;
        uint32_t pos = 2;

        if (len == 126) {
            if (c->rlen < 4) return;
            len = ((uint32_t)b[2] << 8) | b[3];
            pos = 4;
        } else if (len == 127) {
            if (c->rlen < 10) return;
            len = 0;
            for (int i = 0; i < 8; i++) len = (len << 8) | b[2 + i];
            pos = 10;
            if (len > HOST_FRAME_MAX) { conn_close(c); return; }
        }

        uint32_t need = pos + (masked ? 4 : 0) + len;
        if (need > HOST_FRAME_MAX) { conn_close(c); return; }
        if (c->rlen < need) return;

        uint8_t msg[HOST_FRAME_MAX];
        const uint8_t *payload = b + pos + (masked ? 4 : 0);
        if (masked) {
            const uint8_t *mask = b + pos;
            for (uint32_t i = 0; i < len; i++) msg[i] = payload[i] ^ mask[i & 3];
        } else {
            memcpy(msg, payload, len);
        }
        msg[len] = 0;

        ws_handle_frame(c, opcode, msg, len);
        if (!c->used) return;

        uint32_t used = need;
        memmove(c->rbuf, c->rbuf + used, c->rlen - used);
        c->rlen = (uint16_t)(c->rlen - used);
    }
}

// ---------------------------------------------------------------------------
// HTTP responses
// ---------------------------------------------------------------------------

static void http_headers(host_conn_t *c, int code, const char *reason,
                         const char *ctype, uint32_t body_len)
{
    int n = snprintf((char *)c->hdr, sizeof(c->hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %lu\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        code, reason, ctype, (unsigned long)body_len);
    if (n <= 0) { conn_close(c); return; }
    c->hlen = (uint16_t)n;
    c->hoff = 0;
}

static void http_redirect(host_conn_t *c)
{
    static const char body[] =
        "<!doctype html><meta charset=\"utf-8\">"
        "<meta http-equiv=\"refresh\" content=\"0;url=http://192.168.4.1/\">"
        "<a href=\"http://192.168.4.1/\">PicoDeck hotspot</a>";
    int n = snprintf((char *)c->hdr, sizeof(c->hdr),
        "HTTP/1.1 302 Found\r\n"
        "Location: http://192.168.4.1/\r\n"
        "Content-Type: text/html\r\n"
        "Content-Length: %u\r\n"
        "Connection: close\r\n\r\n",
        (unsigned)(sizeof(body) - 1));
    if (n <= 0 || n >= (int)sizeof(c->hdr)) { conn_close(c); return; }
    c->hlen = (uint16_t)n;
    c->hoff = 0;
    c->src = (const uint8_t *)body;
    c->len = (uint32_t)(sizeof(body) - 1);
    c->off = 0;
    c->mode = 2;
}

static void http_serve(host_conn_t *c)
{
    char *sp = strchr(c->req, ' ');
    char *p = sp ? sp + 1 : NULL;
    bool root = false;

    if (p && p[0] == '/') {
        if (p[1] == ' ' || p[1] == '?') root = true;
        else if (!strncmp(p, "/index.html", 11)) root = true;

        if (!strncmp(p, "/api/status", 11)) {
            status_json(c->body, sizeof(c->body));
            uint32_t n = (uint32_t)strlen(c->body);
            http_headers(c, 200, "OK", "application/json", n);
            c->src = (const uint8_t *)c->body;
            c->len = n;
            c->off = 0;
            c->mode = 2;
            return;
        }
    }

    if (root) {
        if (game_mode && html_addr && html_len) {
            http_headers(c, 200, "OK", "text/html; charset=utf-8", html_len);
            c->src = (const uint8_t *)html_addr;
            c->len = html_len;
            c->off = 0;
            c->mode = 2;
            return;
        }
        http_headers(c, 200, "OK", "text/html; charset=utf-8",
                     (uint32_t)(sizeof(PAGE) - 1));
        c->src = (const uint8_t *)PAGE;
        c->len = (uint32_t)(sizeof(PAGE) - 1);
        c->off = 0;
        c->mode = 2;
        return;
    }

    // Captive portal: while the hotspot is up, unknown requests (OS
    // connectivity probes, wrong host names) redirect to the status page.
    if (wifi_ap_active()) {
        http_redirect(c);
        return;
    }

    static const char nf[] = "not found\n";
    http_headers(c, 404, "Not Found", "text/plain", (uint32_t)(sizeof(nf) - 1));
    c->src = (const uint8_t *)nf;
    c->len = (uint32_t)(sizeof(nf) - 1);
    c->off = 0;
    c->mode = 2;
}

// ---------------------------------------------------------------------------
// TCP callbacks
// ---------------------------------------------------------------------------

static host_conn_t *conn_from_arg(void *arg)
{
    host_conn_t *c = (host_conn_t *)arg;
    if (!c) return NULL;
    for (int i = 0; i < conns_max; i++)
        if (&conns[i] == c) return c;
    return NULL;
}

static err_t host_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    (void)err;
    host_conn_t *c = conn_from_arg(arg);
    if (!c) {
        if (p) pbuf_free(p);
        return ERR_OK;
    }
    if (!p) {
        conn_close(c);
        return ERR_OK;
    }

    tcp_recved(pcb, p->tot_len);

    if (!c->ws) {
        // An HTTP response can be pumping while the browser finishes sending
        // headers; discard the extra request bytes.
        if (c->mode == 2) { pbuf_free(p); return ERR_OK; }

        u16_t space = (u16_t)(sizeof(c->req) - 1 - c->req_len);
        u16_t n = pbuf_copy_partial(p, c->req + c->req_len, space, 0);
        c->req_len += n;
        c->req[c->req_len] = 0;
        pbuf_free(p);

        if (!strstr(c->req, "\r\n\r\n")) {
            if (c->req_len < sizeof(c->req) - 1) return ERR_OK;
            // Long browser header block: a plain GET only needs the request
            // line. Serve it instead of resetting the socket. WebSocket
            // upgrades still need the full headers.
            if (!strncmp(c->req, "GET ", 4) && !strstr(c->req, "pgrade")) {
                http_serve(c);
                c->req_len = 0;
                return ERR_OK;
            }
            conn_close(c);
            return ERR_OK;
        }

        char *up = NULL;
        char upbuf[24];
        if (header_value(c->req, "Upgrade", upbuf, sizeof(upbuf))) up = upbuf;
        if (up && strncasecmp(up, "websocket", 9) == 0) {
            ws_handshake(c);
        } else {
            http_serve(c);
        }
        c->req_len = 0;
        return ERR_OK;
    }

    // WebSocket data.
    u16_t space = (u16_t)(sizeof(c->rbuf) - c->rlen);
    u16_t n = pbuf_copy_partial(p, c->rbuf + c->rlen, space, 0);
    c->rlen += n;
    pbuf_free(p);
    if (n == 0 || c->rlen == sizeof(c->rbuf)) { conn_close(c); return ERR_OK; }
    ws_consume(c);
    return ERR_OK;
}

static void host_err(void *arg, err_t err)
{
    (void)err;
    host_conn_t *c = conn_from_arg(arg);
    if (!c) return;
    int slot = c->slot;
    bool was_ws = c->ws;
    char ip[16];
    strcpy(ip, c->ip);

    c->pcb = NULL;
    c->used = 0;
    c->ws = 0;
    c->mode = 0;
    c->src = NULL;
    c->req_len = 0;
    c->rlen = 0;
    int ci = (int)(c - conns);
    if (ci >= 0 && ci < HOST_MAX_CONN) conn_pcbs[ci] = NULL;

    if (was_ws && game_mode && slot < HOST_SLOTS) {
        push_event(HOST_EV_DISCONNECT, (uint8_t)slot, ip);
        __dmb();
        sh->host_clients = client_mask();
    }
}

static err_t host_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    (void)err;

    int i = conn_alloc();
    if (i < 0) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    host_conn_t *c = &conns[i];
    c->pcb = pcb;
    conn_pcbs[i] = pcb;
    ip4_addr_t *ra = ip_2_ip4(&pcb->remote_ip);
    if (ra) {
        snprintf(c->ip, sizeof(c->ip), "%s", ip4addr_ntoa(ra));
    } else {
        strcpy(c->ip, "?");
    }
    tcp_arg(pcb, c);
    tcp_recv(pcb, host_recv);
    tcp_err(pcb, host_err);
    tcp_nagle_disable(pcb);
    return ERR_OK;
}

// ---------------------------------------------------------------------------
// outbound pump
// ---------------------------------------------------------------------------

// Returns 1 when the current message is finished, 0 if more data is pending.
static int conn_pump(host_conn_t *c)
{
    if (!c->pcb || c->mode == 0) return 1;

    uint16_t snd = tcp_sndbuf(c->pcb);

    while (c->hoff < c->hlen && snd > 0) {
        uint16_t n = (uint16_t)(c->hlen - c->hoff);
        if (n > snd) n = snd;
        if (tcp_write(c->pcb, c->hdr + c->hoff, n, TCP_WRITE_FLAG_COPY) != ERR_OK)
            break;
        c->hoff += n;
        snd -= n;
    }

    while (c->off < c->len && snd > 0) {
        uint32_t remain = c->len - c->off;
        uint16_t n = remain > snd ? snd : (uint16_t)remain;
        if (n > 1024) n = 1024;
        // HTTP bodies point into the app's flash (stable, so no copy).
        // Snapshots point into app RAM, so they must be copied.
        uint8_t flags = (c->mode == 2) ? 0 : TCP_WRITE_FLAG_COPY;
        if (tcp_write(c->pcb, c->src + c->off, n, flags) != ERR_OK)
            break;
        c->off += n;
        snd -= n;
    }

    tcp_output(c->pcb);

    if (c->hoff >= c->hlen && c->off >= c->len) {
        uint8_t mode = c->mode;
        c->mode = 0;
        c->src = NULL;
        c->hoff = c->hlen = 0;
        c->off = c->len = 0;
        if (mode == 2) conn_close(c);
        return 1;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// public API
// ---------------------------------------------------------------------------

void wifi_web_host_set_html(uint32_t addr, uint32_t len)
{
    html_addr = addr;
    html_len = len;
    sh->host_html_addr = addr;
    sh->host_html_len = len;
}

void wifi_web_host_set_snapshot(uint32_t addr, uint32_t stride, uint32_t max)
{
    snap_addr = addr;
    snap_stride = stride;
    snap_max = max;
    sh->host_snap_addr = addr;
    sh->host_snap_stride = stride;
    sh->host_snap_max = max;
}

void wifi_web_host_set_conns(uint32_t addr, uint32_t bytes)
{
    conn_hdr_addr = 0;
    conns_bytes = 0;
    if (addr && bytes >= WIFI_HOST_CONN_HDR + sizeof(host_conn_t) * HOST_MAX_CONN) {
        conn_hdr_addr = addr;
        conns_bytes = bytes - WIFI_HOST_CONN_HDR;
    }
}

static bool host_conn_valid(void)
{
    if (!conn_hdr_addr) return false;
    return *(volatile uint32_t *)(uintptr_t)conn_hdr_addr == WIFI_HOST_CONN_MAGIC;
}

static bool start_listener(void)
{
    if (host_listen) return true;
    host_listen = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (!host_listen) return false;
    if (tcp_bind(host_listen, IP_ANY_TYPE, HOST_PORT) != ERR_OK) goto fail;
    host_listen = tcp_listen_with_backlog(host_listen, 4);
    if (!host_listen) goto fail;
    tcp_accept(host_listen, host_accept);
    return true;
fail:
    if (host_listen) { tcp_close(host_listen); host_listen = NULL; }
    return false;
}

static void close_listener(void)
{
    if (host_listen) {
        tcp_close(host_listen);
        host_listen = NULL;
    }
}

static void close_current_conns(void)
{
    if (!conns) return;
    for (int i = 0; i < conns_max; i++)
        if (conns[i].used) conn_close(&conns[i]);
}

int wifi_web_host_start(const char *ssid, const char *pass)
{
    if (host_active) return -1;
    if (!html_addr || !html_len || !snap_addr || !snap_stride) {
        sh->host_state = 3;
        __dmb();
        return -2;
    }
    if (!conn_hdr_addr || conns_bytes < sizeof(host_conn_t) * HOST_MAX_CONN) {
        sh->host_state = 3;
        __dmb();
        return -2;
    }
    if (!host_conn_valid()) {
        sh->host_state = 3;
        __dmb();
        return -2;
    }

    // Use the module's native hotspot (wifi_ap.c). If the launcher already
    // started it (companion mode), reuse it and leave ownership with the
    // launcher so stopping the game does not kill its link.
    bool started_ap = false;
    if (!wifi_ap_active()) {
        if (!ssid || !ssid[0] || !wifi_ap_start(ssid, pass, 0)) {
            sh->host_state = 3;
            __dmb();
            return -3;
        }
        started_ap = true;
    }
    host_owns_ap = started_ap;

    // Switch the native server from the status page to the game host.
    close_current_conns();
    conns = (host_conn_t *)(uintptr_t)(conn_hdr_addr + WIFI_HOST_CONN_HDR);
    conns_max = HOST_MAX_CONN;
    memset(conns, 0, sizeof(host_conn_t) * HOST_MAX_CONN);
    for (int i = 0; i < WEB_MAX_CONNS; i++) conn_pcbs[i] = NULL;
    game_mode = true;

    if (!start_listener()) {
        game_mode = false;
        conns = status_conns;
        conns_max = WEB_STATUS_CONNS;
        if (started_ap) wifi_ap_stop();
        host_owns_ap = false;
        sh->host_state = 3;
        __dmb();
        return -3;
    }

    sh->host_state = 1;
    sh->host_clients = 0;
    sh->host_in_head = sh->host_in_tail = 0;
    sh->host_ev_head = sh->host_ev_tail = 0;
    for (int i = 0; i < HOST_BANS; i++) ban_until[i] = 0;
    __dmb();

    strncpy((char *)sh->host_ip, wifi_ap_ip(), sizeof(sh->host_ip) - 1);
    sh->host_ip[sizeof(sh->host_ip) - 1] = 0;
    strncpy((char *)sh->host_ssid, wifi_ap_ssid(), sizeof(sh->host_ssid) - 1);
    sh->host_ssid[sizeof(sh->host_ssid) - 1] = 0;
    // Drop any snapshot state left over from a previous host session.
    sh->host_snap_seq = 0;
    sh->host_snap_len = 0;
    sh->host_snap_ack = 0;
    host_active = true;
    sh->host_state = 2;
    __dmb();
    return 0;
}

void wifi_web_host_stop(void)
{
    // If the app is gone, its table is invalid; close only the tracked pcbs.
    if (host_active && !host_conn_valid()) { host_abort(); return; }

    close_current_conns();
    if (host_owns_ap) {
        wifi_ap_stop();
        host_owns_ap = false;
    }
    game_mode = false;
    conns = status_conns;
    conns_max = WEB_STATUS_CONNS;
    memset(status_conns, 0, sizeof(status_conns));
    for (int i = 0; i < WEB_MAX_CONNS; i++) conn_pcbs[i] = NULL;
    conn_hdr_addr = 0;
    conns_bytes = 0;
    host_active = false;
    sh->host_state = 0;
    sh->host_clients = 0;
    sh->host_ip[0] = 0;
    start_listener();               // resume the native status server
    __dmb();
}

bool wifi_web_host_active(void)
{
    return host_active;
}

const char *wifi_web_host_ip(void)
{
    return wifi_ap_ip();
}

const char *wifi_web_host_ssid(void)
{
    return wifi_ap_ssid();
}

void wifi_web_host_kick(int slot)
{
    if (slot < 0 || slot >= HOST_SLOTS) return;
    for (int i = 0; i < conns_max; i++) {
        host_conn_t *c = &conns[i];
        if (!c->used || !c->ws || c->slot != slot) continue;
        ip4_addr_t *ra = c->pcb ? ip_2_ip4(&c->pcb->remote_ip) : NULL;
        if (ra) ip_ban(ra->addr);
        // Let the current frame finish, then send the reason and close.
        c->close_reason = HOST_CLOSE_KICKED;
        if (c->mode == 0) {
            conn_send_close_reason(c);
            conn_close(c);
        }
        return;
    }
}

// The app went away (crash/exit) and its RAM was reused: drop the tracked
// sockets without touching the now-invalid game table, then resume status.
static void host_abort(void)
{
    for (int i = 0; i < WEB_MAX_CONNS; i++) {
        struct tcp_pcb *pcb = conn_pcbs[i];
        conn_pcbs[i] = NULL;
        if (!pcb) continue;
        tcp_arg(pcb, NULL);
        tcp_recv(pcb, NULL);
        tcp_err(pcb, NULL);
        if (tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
    }
    if (host_owns_ap) {
        wifi_ap_stop();
        host_owns_ap = false;
    }
    game_mode = false;
    conns = status_conns;
    conns_max = WEB_STATUS_CONNS;
    memset(status_conns, 0, sizeof(status_conns));
    conn_hdr_addr = 0;
    conns_bytes = 0;
    host_active = false;
    sh->host_state = 0;
    sh->host_clients = 0;
    sh->host_ip[0] = 0;
    start_listener();
    __dmb();
}

static void web_game_poll(void)
{
    if (!host_active) return;
    if (!host_conn_valid()) { host_abort(); return; }

    uint32_t seq = sh->host_snap_seq;
    uint32_t len = sh->host_snap_len;
    if (len > snap_max) len = snap_max;
    uint32_t ack = sh->host_snap_ack;
    bool any_ws = false;

    for (int i = 0; i < conns_max; i++) {
        host_conn_t *c = &conns[i];
        if (!c->used || !c->pcb) continue;

        conn_pump(c);
        if (!c->used) continue;

        if (!c->ws) continue;
        any_ws = true;

        if (c->mode == 0 && c->close_reason) {
            conn_send_close_reason(c);
            conn_close(c);
            continue;
        }

        if (c->mode == 0 && len > 0 && seq != c->snap_seq) {
            uint32_t use = seq;
            uint32_t base = snap_addr + (use & 3u) * snap_stride;
            c->src = (const uint8_t *)base;
            c->len = len;
            c->off = 0;
            c->hlen = (uint16_t)ws_header(c->hdr, len);
            c->hoff = 0;
            c->mode = 1;
            c->snap_seq = use;
            if ((int32_t)(use - ack) > 0) ack = use;
            conn_pump(c);
        }
    }

    if (!any_ws) ack = seq;
    sh->host_snap_ack = ack;
}

// ---------------------------------------------------------------------------
// native status server + game mode switch
// ---------------------------------------------------------------------------

bool wifi_web_active(void)
{
    return host_listen != NULL;
}

int wifi_web_clients(void)
{
    int n = 0;
    for (int i = 0; i < conns_max; i++)
        if (conns[i].used && conns[i].ws) n++;
    return n;
}

void wifi_web_start(void)
{
    if (host_listen) return;
    if (!host_active) {
        conns = status_conns;
        conns_max = WEB_STATUS_CONNS;
        game_mode = false;
        memset(status_conns, 0, sizeof(status_conns));
    }
    start_listener();
}

void wifi_web_stop(void)
{
    if (host_active) {
        if (host_conn_valid()) wifi_web_host_stop();
        else host_abort();
    } else {
        close_current_conns();
    }
    close_listener();
    game_mode = false;
    conns = status_conns;
    conns_max = WEB_STATUS_CONNS;
    conn_hdr_addr = 0;
    conns_bytes = 0;
    host_active = false;
}

void wifi_web_poll(void)
{
    if (game_mode) {
        web_game_poll();
        return;
    }

    for (int i = 0; i < conns_max; i++) {
        host_conn_t *c = &conns[i];
        if (c->used && c->mode) conn_pump(c);
    }

    uint32_t now = to_ms_since_boot(get_absolute_time());
    if ((uint32_t)(now - last_status) >= 1000u) {
        last_status = now;
        for (int i = 0; i < conns_max; i++) {
            host_conn_t *c = &conns[i];
            if (!c->used || !c->ws || c->slot != 0xFF) continue;
            status_json(c->body, sizeof(c->body));
            ws_send_text(c, c->body);
        }
    }
}
