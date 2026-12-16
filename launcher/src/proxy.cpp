// ****************************************************************************
//              PicoDeck — HTTPS proxy config
// ****************************************************************************

#include "../include.h"
#include "proxy.h"
#include "native_wifi.h"

static char g_host[16];
static char g_token[17];
static int  g_port;
static Bool g_active;
static char g_buf[256];

static Bool LoadFile(const char* path, char* host, char* token, int* port)
{
    DiskAutoMount();
    sFile f;
    FileInit(&f);
    if (!FileOpen(&f, path)) return False;
    u32 n = FileRead(&f, g_buf, sizeof(g_buf) - 1);
    FileClose(&f);
    if (n == 0 || n >= sizeof(g_buf)) return False;
    g_buf[n] = 0;

    // Format: host|port|token (single line; token is 16 hex chars).
    char* p = g_buf;
    int i = 0;
    while (*p && *p != '|' && i < 15) host[i++] = *p++;
    host[i] = 0;
    if (*p != '|' || !host[0]) return False;
    p++;
    *port = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9')
    {
        *port = *port * 10 + (*p++ - '0');
        digits++;
        if (*port > 65535) return False;
    }
    if (!digits || *p != '|' || *port <= 0) return False;
    p++;
    for (i = 0; i < 16; i++)
    {
        if (!*p || *p == '\n' || *p == '\r') return False;
        token[i] = *p++;
    }
    token[16] = 0;
    return *p == 0 || *p == '\n' || *p == '\r';
}

Bool ProxyLoad(void)
{
    g_active = False;
    if (!LoadFile("/Conf/PROXY.CFG", g_host, g_token, &g_port)) return False;
    g_active = True;
    return True;
}

Bool ProxyActive(void) { return g_active; }
const char* ProxyHost(void) { return g_host; }
int ProxyPort(void) { return g_port; }
const char* ProxyToken(void) { return g_token; }

void ProxyApplyToModule(void)
{
    if (!NativeWifiReady()) return;
    if (!g_active)
    {
        NativeWifiSend("PROXY CLEAR");
        return;
    }
    char line[96];
    strcpy(line, "PROXY SET ");
    strcat(line, g_host);
    strcat(line, "|");
    DecNum(line + StrLen(line), (u32)g_port, 0);
    strcat(line, "|");
    strcat(line, g_token);
    NativeWifiSend(line);
}

Bool ProxyRootPresent(void)
{
    DiskAutoMount();
    return FileExist("/PROXY.PXY");
}

static Bool PingProxy(const char* host, int port, const char* token)
{
    char url[128];
    strcpy(url, "http://");
    strcat(url, host);
    strcat(url, ":");
    DecNum(url + StrLen(url), (u32)port, 0);
    strcat(url, "/T/");
    strcat(url, token);
    strcat(url, "/ping");
    int len = 0;
    const char* resp = NativeWifiHttpGet(url, &len);
    return resp && len >= 12 && memcmp(resp, "HTTP/", 5) == 0 &&
           resp[9] == '2' && resp[10] == '0' && resp[11] == '0';
}

Bool ProxyPing(void)
{
    if (!g_active || !NativeWifiLinkUp()) return False;
    return PingProxy(g_host, g_port, g_token);
}

const char* ProxyInstallFromRoot(void)
{
    char host[16], token[17];
    int port;
    if (!LoadFile("/PROXY.PXY", host, token, &port))
        return "Bad PROXY.PXY";
    if (!NativeWifiLinkUp())
        return "No WiFi link";
    if (!PingProxy(host, port, token))
        return "Proxy unreachable";

    DirCreate("/Conf");
    u32 flen = (u32)StrLen(g_buf);
    sFile f;
    FileInit(&f);
    FileDelete("/Conf/PROXY.CFG");
    if (!FileCreate(&f, "/Conf/PROXY.CFG")) return "SD write failed.";
    Bool ok = (FileWrite(&f, g_buf, flen) == flen);
    FileClose(&f);
    DiskFlush();
    if (!ok || !ProxyLoad()) return "Verify failed.";

    u8 a = GetFileAttr("/Conf/PROXY.CFG");
    SetFileAttr("/Conf/PROXY.CFG", (u8)(a | ATTR_HID));
    FileDelete("/PROXY.PXY");
    ProxyApplyToModule();
    return NULL;
}

void ProxyRemove(void)
{
    FileDelete("/Conf/PROXY.CFG");
    g_active = False;
    ProxyApplyToModule();
}
