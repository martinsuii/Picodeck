// ****************************************************************************
//
//              PicoDeck WiFi module - HTTP + WebSocket server
//
//   A small server on port 80. It serves a status page, /api/status and a
//   WebSocket endpoint (/ws) that pushes JSON status frames. File transfer
//   stays on the companion TCP port 2323; this server is intentionally small
//   so it fits the module's RAM budget.
//
// ****************************************************************************

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdbool.h>

#include "pico.h"
#include "pico/time.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"

#include "wifi_ap.h"
#include "wifi_shared.h"
#include "wifi_web.h"

#define WEB_PORT        80
#define WEB_MAX_CONN    2
#define WEB_REQ_MAX     352
#define WEB_HDR_MAX     160
#define WEB_WS_SLOTS    2

#define WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

typedef struct {
    struct tcp_pcb *pcb;
    uint8_t used;
    uint8_t ws;
    uint8_t mode;              // 0 idle, 1 response being pumped
    char req[WEB_REQ_MAX];
    uint16_t req_len;
    const uint8_t *src;
    uint32_t len;
    uint32_t off;
    char hdr[WEB_HDR_MAX];
    uint16_t hlen;
    uint16_t hoff;
    char body[160];
} web_conn_t;

static web_conn_t conns[WEB_MAX_CONN];
static struct tcp_pcb *web_listen;
static uint32_t last_status;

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

// ---------------------------------------------------------------------------
// SHA-1 + base64 for the WebSocket handshake
// ---------------------------------------------------------------------------

typedef struct {
    uint32_t h[5];
    uint64_t bytes;
    uint8_t buf[64];
    uint32_t buflen;
} sha1_ctx;

static uint32_t rol32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

static void sha1_block(sha1_ctx *c, const uint8_t *p)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = c->h[0], b = c->h[1], d = c->h[2], e = c->h[3], f = c->h[4];
    for (int i = 0; i < 80; i++)
    {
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
    while (len)
    {
        uint32_t n = 64 - c->buflen;
        if (n > len) n = len;
        memcpy(c->buf + c->buflen, p, n);
        c->buflen += n; p += n; len -= n;
        if (c->buflen == 64) { sha1_block(c, c->buf); c->buflen = 0; }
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
    for (int i = 0; i < 5; i++)
    {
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
    while (i + 2 < len)
    {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out[o++] = tbl[(v >> 18) & 63]; out[o++] = tbl[(v >> 12) & 63];
        out[o++] = tbl[(v >> 6) & 63];  out[o++] = tbl[v & 63];
        i += 3;
    }
    if (i < len)
    {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < len) v |= (uint32_t)in[i + 1] << 8;
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = (i + 1 < len) ? tbl[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = 0;
}

// ---------------------------------------------------------------------------
// status JSON
// ---------------------------------------------------------------------------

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
// response pump
// ---------------------------------------------------------------------------

static void conn_close(web_conn_t *c)
{
    if (c->pcb) {
        tcp_arg(c->pcb, NULL);
        tcp_recv(c->pcb, NULL);
        tcp_err(c->pcb, NULL);
        if (tcp_close(c->pcb) != ERR_OK) tcp_abort(c->pcb);
        c->pcb = NULL;
    }
    c->used = 0;
    c->ws = 0;
    c->mode = 0;
    c->req_len = 0;
    c->src = NULL;
    c->len = c->off = 0;
}

static int conn_index(web_conn_t *c)
{
    for (int i = 0; i < WEB_MAX_CONN; i++) if (&conns[i] == c) return i;
    return -1;
}

static void send_response(web_conn_t *c, int code, const char *reason,
                          const char *type, const char *body, uint32_t len)
{
    int n = snprintf(c->hdr, sizeof(c->hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
        code, reason, type, (unsigned long)len);
    if (n <= 0) { conn_close(c); return; }
    c->hlen = (uint16_t)n;
    c->hoff = 0;
    c->src = (const uint8_t *)body;
    c->len = len;
    c->off = 0;
    c->mode = 1;
}

static void pump(web_conn_t *c)
{
    if (!c->pcb || c->mode == 0) return;
    uint16_t snd = tcp_sndbuf(c->pcb);

    while (c->hoff < c->hlen && snd > 0)
    {
        uint16_t n = (uint16_t)(c->hlen - c->hoff);
        if (n > snd) n = snd;
        if (tcp_write(c->pcb, c->hdr + c->hoff, n, TCP_WRITE_FLAG_COPY) != ERR_OK) break;
        c->hoff += n; snd -= n;
    }
    while (c->off < c->len && snd > 0)
    {
        uint32_t rem = c->len - c->off;
        uint16_t n = rem > snd ? snd : (uint16_t)rem;
        if (n > 1024) n = 1024;
        if (tcp_write(c->pcb, c->src + c->off, n, 0) != ERR_OK) break;
        c->off += n; snd -= n;
    }
    tcp_output(c->pcb);

    if (c->hoff >= c->hlen && c->off >= c->len) {
        c->mode = 0;
        conn_close(c);
    }
}

// ---------------------------------------------------------------------------
// WebSocket
// ---------------------------------------------------------------------------

static void ws_send(web_conn_t *c, const char *text)
{
    if (!c->pcb || !c->ws) return;
    uint32_t n = (uint32_t)strlen(text);
    uint8_t h[4];
    int hl;
    if (n < 126) { h[0] = 0x81; h[1] = (uint8_t)n; hl = 2; }
    else { h[0] = 0x81; h[1] = 126; h[2] = (uint8_t)(n >> 8); h[3] = (uint8_t)n; hl = 4; }
    if (tcp_sndbuf(c->pcb) < n + hl) return;
    tcp_write(c->pcb, h, (u16_t)hl, TCP_WRITE_FLAG_COPY);
    tcp_write(c->pcb, text, (u16_t)n, TCP_WRITE_FLAG_COPY);
    tcp_output(c->pcb);
}

static void ws_handshake(web_conn_t *c)
{
    char key[64];
    char *p = strstr(c->req, "Sec-WebSocket-Key:");
    if (!p) { conn_close(c); return; }
    p += 18;
    while (*p == ' ') p++;
    char *e = p;
    while (*e && *e != '\r' && *e != '\n' && (e - p) < (int)sizeof(key) - 1) e++;
    int kl = (int)(e - p);
    memcpy(key, p, (uint32_t)kl); key[kl] = 0;

    char input[96];
    int n = snprintf(input, sizeof(input), "%s%s", key, WS_GUID);
    sha1_ctx ctx; uint8_t dig[20]; char acc[32];
    sha1_init(&ctx); sha1_update(&ctx, input, (uint32_t)n); sha1_final(&ctx, dig);
    base64(dig, 20, acc);

    char resp[160];
    int rn = snprintf(resp, sizeof(resp),
        "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", acc);
    if (rn > 0) { tcp_write(c->pcb, resp, (u16_t)rn, TCP_WRITE_FLAG_COPY); tcp_output(c->pcb); }
    c->ws = 1;
    c->req_len = 0;
    status_json(c->body, sizeof(c->body));
    ws_send(c, c->body);
}

static void ws_frame(web_conn_t *c, const uint8_t *b, int len)
{
    if (len < 2) return;
    uint8_t op = b[0] & 15;
    int masked = (b[1] & 128) != 0;
    int plen = b[1] & 127;
    int pos = 2;
    if (plen == 126) {
        if (len < 4) return;
        plen = (b[2] << 8) | b[3]; pos = 4;
    } else if (plen == 127) {
        return;   // client frames this large are not needed
    }
    if (len < pos + (masked ? 4 : 0) + plen) return;
    if (op == 8) { conn_close(c); return; }
    if (op == 9) {
        uint8_t pong[2] = { 0x8A, 0x00 };
        tcp_write(c->pcb, pong, 2, TCP_WRITE_FLAG_COPY); tcp_output(c->pcb);
        return;
    }
    if (op == 1) {
        // A text command "status" gets a status frame.
        char tmp[32];
        const uint8_t *payload = b + pos + (masked ? 4 : 0);
        int n = plen; if (n > (int)sizeof(tmp) - 1) n = (int)sizeof(tmp) - 1;
        if (masked) for (int i = 0; i < n; i++) tmp[i] = (char)(payload[i] ^ b[pos + (i & 3)]);
        else memcpy(tmp, payload, (uint32_t)n);
        tmp[n] = 0;
        if (strstr(tmp, "status")) {
            status_json(c->body, sizeof(c->body));
            ws_send(c, c->body);
        }
    }
}

// ---------------------------------------------------------------------------
// HTTP request handling
// ---------------------------------------------------------------------------

static void handle_request(web_conn_t *c)
{
    char *sp = strchr(c->req, ' ');
    bool is_ws = strstr(c->req, "Upgrade: websocket") || strstr(c->req, "upgrade: websocket");
    if (is_ws && sp) {
        char *p = sp + 1;
        if (strncmp(p, "/ws", 3) == 0) { ws_handshake(c); return; }
    }

    if (sp && strncmp(sp + 1, "/api/status", 11) == 0) {
        status_json(c->body, sizeof(c->body));
        send_response(c, 200, "OK", "application/json", c->body, (uint32_t)strlen(c->body));
        return;
    }
    if (sp && (strncmp(sp + 1, "/ ", 2) == 0 ||
               strncmp(sp + 1, "/index.html", 11) == 0)) {
        send_response(c, 200, "OK", "text/html; charset=utf-8",
                      PAGE, (uint32_t)(sizeof(PAGE) - 1));
        return;
    }
    send_response(c, 404, "Not Found", "text/plain", "not found\n", 10);
}

// ---------------------------------------------------------------------------
// TCP callbacks
// ---------------------------------------------------------------------------

static web_conn_t *conn_from_arg(void *arg)
{
    web_conn_t *c = (web_conn_t *)arg;
    for (int i = 0; i < WEB_MAX_CONN; i++) if (&conns[i] == c) return c;
    return NULL;
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    (void)err;
    web_conn_t *c = conn_from_arg(arg);
    if (!c) { if (p) pbuf_free(p); return ERR_OK; }
    if (!p) { conn_close(c); return ERR_OK; }

    tcp_recved(pcb, p->tot_len);

    if (c->ws) {
        uint16_t space = (uint16_t)(sizeof(c->req) - c->req_len);
        uint16_t n = pbuf_copy_partial(p, c->req + c->req_len, space, 0);
        c->req_len += n;
        pbuf_free(p);
        if (n == 0) { conn_close(c); return ERR_OK; }
        ws_frame(c, (const uint8_t *)c->req, c->req_len);
        c->req_len = 0;
        return ERR_OK;
    }

    uint16_t space = (uint16_t)(sizeof(c->req) - 1 - c->req_len);
    uint16_t n = pbuf_copy_partial(p, c->req + c->req_len, space, 0);
    c->req_len += n;
    pbuf_free(p);
    c->req[c->req_len] = 0;
    if (strstr(c->req, "\r\n\r\n")) {
        handle_request(c);
        c->req_len = 0;
    } else if (c->req_len >= sizeof(c->req) - 1) {
        conn_close(c);
    }
    return ERR_OK;
}

static void on_error(void *arg, err_t err);

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg; (void)err;
    web_conn_t *c = NULL;
    for (int i = 0; i < WEB_MAX_CONN; i++) if (!conns[i].used) { c = &conns[i]; break; }
    if (!c) { tcp_abort(pcb); return ERR_ABRT; }

    memset(c, 0, sizeof(*c));
    c->used = 1;
    c->pcb = pcb;
    tcp_arg(pcb, c);
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_error);
    tcp_nagle_disable(pcb);
    return ERR_OK;
}

static void on_error(void *arg, err_t err)
{
    (void)err;
    web_conn_t *c = conn_from_arg(arg);
    if (c) { c->pcb = NULL; c->used = 0; c->ws = 0; c->mode = 0; }
}

// ---------------------------------------------------------------------------
// public
// ---------------------------------------------------------------------------

bool wifi_web_active(void) { return web_listen != NULL; }

int wifi_web_clients(void)
{
    int n = 0;
    for (int i = 0; i < WEB_MAX_CONN; i++) if (conns[i].used && conns[i].ws) n++;
    return n;
}

void wifi_web_start(void)
{
    if (web_listen) return;
    web_listen = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (!web_listen) return;
    if (tcp_bind(web_listen, IP_ANY_TYPE, WEB_PORT) != ERR_OK) {
        tcp_close(web_listen); web_listen = NULL; return;
    }
    web_listen = tcp_listen_with_backlog(web_listen, 2);
    if (!web_listen) return;
    tcp_accept(web_listen, on_accept);
}

void wifi_web_stop(void)
{
    for (int i = 0; i < WEB_MAX_CONN; i++) if (conns[i].used) conn_close(&conns[i]);
    if (web_listen) { tcp_close(web_listen); web_listen = NULL; }
}

void wifi_web_poll(void)
{
    for (int i = 0; i < WEB_MAX_CONN; i++) {
        web_conn_t *c = &conns[i];
        if (!c->used) continue;
        if (c->mode) pump(c);
    }

    uint32_t now = to_ms_since_boot(get_absolute_time());
    if ((uint32_t)(now - last_status) >= 1000) {
        last_status = now;
        for (int i = 0; i < WEB_MAX_CONN; i++) {
            web_conn_t *c = &conns[i];
            if (c->used && c->ws) {
                status_json(c->body, sizeof(c->body));
                ws_send(c, c->body);
            }
        }
    }
}
