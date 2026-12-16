// ****************************************************************************
//
//                  PicoDeck — Companion Link
//
//   Line-based control protocol used by the desktop/Android companion app.
//   Works over USB CDC and over the native WiFi module's TCP server.
//
// ****************************************************************************

#include "../include.h"
#include "companion.h"
#include "menu.h"
#include "theme.h"
#include "native_wifi.h"
#include "../../wifi_module/wifi_shared.h"
#include "log.h"

#if LAUNCHER_HAS_COMPANION

#define CMP_LINE_MAX  160
#define CMP_PORT      2323
#define CMP_PUT_MAX   8192

extern "C" void RuntimeTerm(void);
extern "C" void WatchdogSetup(u32 us, Bool pause_debug);


static char g_put_name[THEME_NAME_LEN];
static sFile g_put_file;
static Bool g_putting = False;
static u32  g_put_bytes = 0;
static Bool g_put_uart = False;

// -1 = USB CDC, 0/1 = native WiFi TCP connection index.
static int g_reply_conn = -1;

static char* g_cap_buf = NULL;
static int   g_cap_len = 0;
static int   g_cap_max = 0;

static void CapAppend(const char* s)
{
    if (!g_cap_buf || !s) return;
    while (*s && g_cap_len < g_cap_max - 1)
        g_cap_buf[g_cap_len++] = *s++;
    if (g_cap_len < g_cap_max - 1)
        g_cap_buf[g_cap_len++] = '\n';
    g_cap_buf[g_cap_len] = 0;
}

static void DispatchLine(const char* line, int conn) __attribute__((noinline, section(".late")));

// ---------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------

static void UsbStr(const char* s)
{
    while (*s) UsbDevCdcWriteChar(*s++);
}

// Send one protocol line to the active transport.
static void UsbReply(const char* s)
{
    UsbStr(s);
    UsbStr("\r\n");
}

static void AppendN(char* dst, const char* src, int max)
{
    int n = (int)StrLen(dst);
    while (*src && n < max - 1) dst[n++] = *src++;
    dst[n] = 0;
}

static void Reply(const char* s)
{
    if (g_cap_buf) { CapAppend(s); return; }
    if (g_reply_conn < 0)
    {
        UsbReply(s);
        return;
    }
    if (!NativeWifiReady()) return;

    // WiFi replies go back through the module's command ring. Wait for space
    // so a directory listing or download cannot lose a line.
    char buf[WIFI_LINE_MAX];
    char num[8];
    strcpy(buf, "#R ");
    DecNum(num, (u32)g_reply_conn, 0);
    strcat(buf, num);
    strcat(buf, " ");
    AppendN(buf, s ? s : "", sizeof(buf));
    (void)NativeWifiSendWait(buf, 3000);
}

static void ReplyNum(const char* prefix, u32 v)
{
    char buf[48];
    strcpy(buf, prefix);
    DecNum(buf + StrLen(buf), v, 0);
    Reply(buf);
}

// ---------------------------------------------------------------------------
// Status / apps / themes
// ---------------------------------------------------------------------------

static void CmdStatus(void)
{
    int mv = LauncherBatMv();
    int pct = (mv - BATTERY_EMPTY_INT) * 100 /
              (BATTERY_FULL_INT - BATTERY_EMPTY_INT);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;

    const char* theme = ThemeActiveName();
    if (!theme || !theme[0]) theme = "(default)";

    char buf[96];
    strcpy(buf, "STATUS ");
    strcat(buf, LAUNCHER_VERSION_STR);
    strcat(buf, " ");
    DecNum(buf + StrLen(buf), (u32)mv, 0);
    strcat(buf, " ");
    DecNum(buf + StrLen(buf), (u32)pct, 0);
    strcat(buf, DiskValid() ? " 1" : " 0");
    strcat(buf, UsbDevCdcIsMounted() ? " 1" : " 0");
    strcat(buf, NativeWifiLinkUp() ? " 1" : " 0");
    strcat(buf, " ");
    strcat(buf, theme);
    Reply(buf);
}

static void CmdInfo(void)
{
    char buf[64];
    strcpy(buf, "INFO ");
    strcat(buf, LAUNCHER_VERSION_STR);
#if LAUNCHER_2MB
    strcat(buf, " 2MB");
#else
    strcat(buf, " 1MB");
#endif
    Reply(buf);
    Reply(UsbDevCdcIsMounted() ? "USB mounted" : "USB idle");
    if (NativeWifiLinkUp())
    {
        strcpy(buf, "WiFi ");
        strcat(buf, NativeWifiIp());
        Reply(buf);
    }
}

static void CmdApps(void)
{
    int n = CompanionAppCount();
    ReplyNum("APPS ", (u32)n);
    for (int i = 0; i < n; i++)
    {
        char buf[64];
        strcpy(buf, "APP ");
        DecNum(buf + StrLen(buf), (u32)i, 0);
        strcat(buf, " ");
        strcat(buf, CompanionAppLabel(i));
        Reply(buf);
    }
    Reply("END");
}

static void CmdThemes(void)
{
    static char names[THEME_MAX_FILES][THEME_NAME_LEN];
    int n = 0;
    if (DiskValid()) n = ThemeList(names, THEME_MAX_FILES);

    ReplyNum("THEMES ", (u32)n);
    for (int i = 0; i < n; i++)
    {
        char buf[THEME_NAME_LEN + 8];
        strcpy(buf, "THEME ");
        strcat(buf, names[i]);
        Reply(buf);
    }
    Reply("END");
}

static void CmdLaunch(const char* args)
{
    int id = 0;
    while (*args == ' ') args++;
    while (*args >= '0' && *args <= '9') { id = id * 10 + (*args - '0'); args++; }

    const char* label = CompanionAppLabel(id);
    if (!label) { Reply("ERR app id"); return; }

    Reply("OK launching");
    WaitMs(30);
    CompanionAppLaunch(id);
}

// ---------------------------------------------------------------------------
// Theme upload (text only, terminated by a single '.')
// ---------------------------------------------------------------------------

static Bool ThemeNameOk(const char* name)
{
    int n = 0;
    if (!name[0] || name[0] == '.') return False;
    while (*name)
    {
        char c = *name++;
        Bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                  c == '.' || c == ' ';
        if (!ok || ++n >= THEME_NAME_LEN - 1) return False;
    }
    return True;
}

static void CmdThemePut(const char* name)
{
    char path[THEME_NAME_LEN + 16];

    while (*name == ' ') name++;
    if (!ThemeNameOk(name)) { Reply("ERR name"); return; }
    if (!DiskValid()) { Reply("ERR no sd"); return; }

    strcpy(g_put_name, name);
    DirCreate("/themes");
    strcpy(path, "/themes/");
    strcat(path, name);

    FileInit(&g_put_file);
    if (FileIsOpen(&g_put_file)) FileClose(&g_put_file);
    FileDelete(path);
    if (!FileCreate(&g_put_file, path)) { Reply("ERR create"); return; }

    g_putting = True;
    g_put_bytes = 0;
    g_put_uart = False;
    Reply("READY");
}

static void PutLine(const char* line)
{
    if (StrComp(line, ".") == 0)
    {
        FileClose(&g_put_file);
        g_putting = False;

        // Reload the active theme so a changed file shows up immediately.
        ThemeLoad();

        char buf[32];
        strcpy(buf, "OK ");
        DecNum(buf + StrLen(buf), g_put_bytes, 0);
        Reply(buf);
        return;
    }

    u32 len = StrLen(line);
    if (g_put_bytes + len + 1 > CMP_PUT_MAX)
    {
        Reply("ERR too big");
        return;
    }
    FileWrite(&g_put_file, line, len);
    FileWrite(&g_put_file, "\n", 1);
    g_put_bytes += len + 1;
}

// ---------------------------------------------------------------------------
// SD file service (FS ...)
// ---------------------------------------------------------------------------

#define FS_PATH_MAX   120
#define FS_PUT_BUF    512
#define FS_PUT_LIMIT  (64u * 1024u * 1024u)

typedef struct {
    Bool active;
    int  conn;
    char path[FS_PATH_MAX + 1];
    sFile file;
    u32 total;
    u32 written;
    u32 buf_len;
    u32 last_ms;
    u8  buf[FS_PUT_BUF];
} FsPut;

static FsPut g_fsput;

static Bool FsPathOk(const char* p)
{
    if (!p || p[0] != '/') return False;
    int n = (int)StrLen(p);
    if (n < 1 || n > FS_PATH_MAX) return False;
    for (int i = 0; i + 1 < n; i++)
        if (p[i] == '.' && p[i + 1] == '.') return False;
    for (int i = 0; i < n; i++)
    {
        u8 c = (u8)p[i];
        if (c < 32 || c == '\\' || c == '|') return False;
    }
    return True;
}

static const char* FsArg(const char* p)
{
    while (*p == ' ') p++;
    return p;
}

static Bool FsMakeParents(const char* path)
{
    char tmp[FS_PATH_MAX + 1];
    StrCopyN(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = 0;

    char* last = NULL;
    for (char* q = tmp; *q; q++) if (*q == '/') last = q;
    if (!last || last == tmp) return True;
    *last = 0;

    char* p = tmp + 1;
    for (;;)
    {
        char* q = p;
        while (*q && *q != '/') q++;
        if (*q) *q = 0;
        if (tmp[0] && !FileExist(tmp)) DirCreate(tmp);
        if (!q) break;
        *q = '/';
        p = q + 1;
    }
    return True;
}

static const char* FsBaseName(const char* path)
{
    const char* name = path;
    for (const char* p = path; *p; p++) if (*p == '/') name = p + 1;
    return name;
}

static void FsList(const char* args)
{
    const char* path = FsArg(args);
    if (!path[0]) path = "/";
    if (!FsPathOk(path)) { Reply("ERR path"); return; }
    if (!DiskValid() && !DiskAutoMount()) { Reply("ERR no sd"); return; }

    sFile find;
    sFileInfo info;
    FileInit(&find);
    if (!FindOpen(&find, path)) { Reply("ERR open"); return; }

    Reply("FS");
    int n = 0;
    while (FindNext(&find, &info, ATTR_DIR_MASK, "*"))
    {
        if (info.namelen == 0 || info.name[0] == '.') continue;
        char name[96];
        int nl = info.namelen;
        if (nl > (int)sizeof(name) - 1) nl = (int)sizeof(name) - 1;
        memcpy(name, info.name, (u32)nl);
        name[nl] = 0;

        char buf[WIFI_LINE_MAX];
        if (info.attr & ATTR_DIR)
        {
            strcpy(buf, "D ");
            AppendN(buf, name, sizeof(buf));
        }
        else
        {
            char num[12];
            strcpy(buf, "F ");
            DecNum(num, info.size, 0);
            strcat(buf, num);
            strcat(buf, " ");
            AppendN(buf, name, sizeof(buf));
        }
        Reply(buf);

        if (++n >= 500) break;
    }
    FindClose(&find);
    Reply("END");
}

static int FsB64Val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int FsB64Decode(const char* s, u8* out, int max)
{
    u32 acc = 0;
    int bits = 0;
    int n = 0;
    for (; *s; s++)
    {
        if (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') continue;
        if (*s == '=') break;
        int v = FsB64Val(*s);
        if (v < 0) return -1;
        acc = (acc << 6) | (u32)v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            if (n < max) out[n++] = (u8)((acc >> bits) & 0xFF);
        }
    }
    return n;
}

static Bool FsPutFlush(void)
{
    if (g_fsput.buf_len == 0) return True;
    u32 n = FileWrite(&g_fsput.file, g_fsput.buf, g_fsput.buf_len);
    if (n != g_fsput.buf_len) return False;
    g_fsput.buf_len = 0;
    return True;
}

static void FsPutAbort(Bool reply, const char* why)
{
    if (!g_fsput.active) return;
    FileClose(&g_fsput.file);
    FileDelete(g_fsput.path);
    g_fsput.active = False;
    g_fsput.buf_len = 0;
    if (reply) Reply(why ? why : "ERR aborted");
}

static char FsUpperChar(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static Bool FsShortSegment(const char* in, char* out, int max)
{
    if (max < 2) return False;
    int base_len = (int)StrLen(in);
    const char* ext = "";
    for (int i = base_len - 1; i >= 0; i--)
        if (in[i] == '.') { base_len = i; ext = in + i + 1; break; }
    if (base_len <= 0) {
        strcpy(out, "FILE");
        return True;
    }

    int o = 0;
    for (int i = 0; i < base_len && o < 8 && o < max - 1; i++)
    {
        char c = FsUpperChar(in[i]);
        if (c <= 32 || c == '<' || c == '>' || c == ':' || c == '"' ||
            c == '/' || c == '\\' || c == '|' || c == '?' || c == '*')
            c = '_';
        out[o++] = c;
    }
    if (o == 0) out[o++] = 'F';

    int el = (int)StrLen(ext);
    if (el > 3) el = 3;
    if (el > 0 && o < max - 2)
    {
        out[o++] = '.';
        for (int i = 0; i < el && o < max - 1; i++)
        {
            char c = FsUpperChar(ext[i]);
            if (c <= 32 || c == '<' || c == '>' || c == ':' || c == '"' ||
                c == '/' || c == '\\' || c == '|' || c == '?' || c == '*')
                c = '_';
            out[o++] = c;
        }
    }
    out[o] = 0;
    return True;
}

static Bool FsShortName(const char* path, char* out, int max)
{
    const char* slash = NULL;
    for (const char* q = path; *q; q++) if (*q == '/') slash = q;
    int dirlen = slash ? (int)(slash - path) + 1 : 1;
    if (dirlen >= max - 1) return False;
    if (!slash)
    {
        out[0] = '/';
        dirlen = 1;
    }
    else
    {
        memcpy(out, path, (u32)dirlen);
    }
    out[dirlen] = 0;

    char seg[16];
    if (!FsShortSegment(slash ? slash + 1 : path, seg, sizeof(seg))) return False;
    int need = (int)StrLen(seg);
    if (dirlen + need >= max) return False;
    memcpy(out + dirlen, seg, (u32)need);
    out[dirlen + need] = 0;
    return True;
}

static void FsPutStart(const char* args)
{
    while (*args == ' ') args++;
    u32 size = 0;
    Bool digits = False;
    while (*args >= '0' && *args <= '9')
    {
        digits = True;
        size = size * 10u + (u32)(*args - '0');
        args++;
    }
    while (*args == ' ') args++;
    const char* path = args;

    if (!digits || !FsPathOk(path)) { Reply("ERR path"); return; }
    char shortpath[FS_PATH_MAX + 1];
    if (!FsShortName(path, shortpath, sizeof(shortpath))) { Reply("ERR name"); return; }
    path = shortpath;
    if (size > FS_PUT_LIMIT) { Reply("ERR too big"); return; }
    if (g_fsput.active) { Reply("ERR busy"); return; }
    if (!DiskValid() && !DiskAutoMount()) { Reply("ERR no sd"); return; }

    u32 free_kb = DiskFreeKB();
    if (free_kb != (u32)-1 && size / 1024u + 64u > free_kb)
    {
        Reply("ERR full");
        return;
    }

    FsMakeParents(path);
    FileInit(&g_fsput.file);
    FileDelete(path);
    if (!FileCreate(&g_fsput.file, path)) { Reply("ERR create"); return; }

    g_fsput.active = True;
    g_fsput.conn = g_reply_conn;
    g_fsput.total = size;
    g_fsput.written = 0;
    g_fsput.buf_len = 0;
    g_fsput.last_ms = Millis();
    StrCopyN(g_fsput.path, path, sizeof(g_fsput.path) - 1);
    g_fsput.path[sizeof(g_fsput.path) - 1] = 0;
    Reply("READY");
}

static void FsPutData(const char* data)
{
    if (!g_fsput.active) { Reply("ERR no upload"); return; }

    u8 tmp[128];
    int n = FsB64Decode(data, tmp, sizeof(tmp));
    if (n < 0) { FsPutAbort(True, "ERR data"); return; }
    if (n == 0) return;
    if (g_fsput.written + (u32)n > g_fsput.total)
    {
        FsPutAbort(True, "ERR size");
        return;
    }

    g_fsput.last_ms = Millis();
    for (int i = 0; i < n; i++)
    {
        g_fsput.buf[g_fsput.buf_len++] = tmp[i];
        g_fsput.written++;
        if (g_fsput.buf_len >= FS_PUT_BUF)
        {
            if (!FsPutFlush()) { FsPutAbort(True, "ERR write"); return; }
        }
    }
}

static void FsPutFinish(void)
{
    if (!g_fsput.active) { Reply("ERR no upload"); return; }
    if (!FsPutFlush()) { FsPutAbort(True, "ERR write"); return; }
    FileClose(&g_fsput.file);

    if (g_fsput.written != g_fsput.total)
    {
        FileDelete(g_fsput.path);
        g_fsput.active = False;
        Reply("ERR size");
        return;
    }

    char buf[WIFI_LINE_MAX];
    char num[12];
    strcpy(buf, "OK ");
    DecNum(num, g_fsput.written, 0);
    strcat(buf, num);
    strcat(buf, " ");
    AppendN(buf, g_fsput.path, sizeof(buf));
    g_fsput.active = False;
    Reply(buf);
}

static void CmdFs(const char* args)
{
    while (*args == ' ') args++;

    if (!StrNComp(args, "LS", 2) && (args[2] == ' ' || args[2] == 0))
    { FsList(args + 2); return; }
    if (!StrNComp(args, "PUT ", 4)) { FsPutStart(args + 4); return; }
    Reply("ERR fs");
}

// ---------------------------------------------------------------------------
// Command dispatch
// ---------------------------------------------------------------------------

static void CmdHelp(void)
{
    Reply("PING|INFO|STATUS|FS|THEME");
    Reply("APPS|THEMES|LAUNCH|BOOT");
}

static void __attribute__((noinline, section(".late"))) Dispatch(const char* line)
{
    if (!line[0]) return;

    if (StrComp(line, "PING") == 0) { Reply("PONG"); return; }
    if (StrComp(line, "INFO") == 0) { CmdInfo(); return; }
    if (StrComp(line, "STATUS") == 0) { CmdStatus(); return; }
    if (StrComp(line, "APPS") == 0) { CmdApps(); return; }
    if (StrComp(line, "THEMES") == 0) { CmdThemes(); return; }

    if (line[0] == 'F' && line[1] == 'S' && (line[2] == ' ' || line[2] == 0))
    { CmdFs(line + 2); return; }
    if (StrComp(line, "HELP") == 0 || StrComp(line, "?") == 0) { CmdHelp(); return; }
    if (StrComp(line, "HOME") == 0) { Reply("OK"); return; }

    if (StrNComp(line, "LAUNCH ", 7) == 0) { CmdLaunch(line + 7); return; }

    if (StrNComp(line, "THEME SET ", 10) == 0)
    {
        const char* name = line + 10;
        if (!DiskValid()) { Reply("ERR no sd"); return; }
        ThemeSetActive(name);
        Reply("OK");
        return;
    }
    if (StrNComp(line, "THEME PUT ", 10) == 0) { CmdThemePut(line + 10); return; }

    // Native WiFi module commands (WIFI CONNECT/SCAN/STATUS, LINK ...).
    if (NativeWifiReady() &&
        (StrNComp(line, "WIFI", 4) == 0 || line[0] == '!'))
    {
        NativeWifiSend(line);
        return;
    }

    if (StrComp(line, "REBOOT") == 0)
    {
        Reply("OK");
        WaitMs(80);
        RuntimeTerm();
        WatchdogSetup(0, False);
        while (1) {}
    }
    if (StrComp(line, "BOOTSEL") == 0)
    {
        Reply("OK");
        WaitMs(80);
        RebootToBootsel();
        return;
    }

    Reply("ERR unknown");
}


static Bool ConsoleAllowed(const char* line)
{
    if (!line || !line[0]) return False;
    if (StrComp(line, "PING") == 0 || StrComp(line, "INFO") == 0 ||
        StrComp(line, "STATUS") == 0 || StrComp(line, "HELP") == 0 ||
        StrComp(line, "?") == 0 || StrComp(line, "APPS") == 0 ||
        StrComp(line, "THEMES") == 0) return True;
    if (StrComp(line, "FS LS") == 0 ||
        (line[0] == 'F' && line[1] == 'S' && line[2] == ' ' &&
         line[3] == 'L' && line[4] == 'S' && line[5] == ' ')) return True;
    return False;
}

int CompanionConsoleExec(const char* line, char* out, int max)
{
    if (!out || max <= 0) return -1;
    out[0] = 0;
    if (!ConsoleAllowed(line))
    {
        StrCopyN(out, "BLOCKED", (u32)(max - 1));
        out[max - 1] = 0;
        return -1;
    }
    if (g_fsput.active || g_putting)
    {
        StrCopyN(out, "ERR busy", (u32)(max - 1));
        out[max - 1] = 0;
        return -1;
    }

    char* old_buf = g_cap_buf;
    int old_len = g_cap_len;
    int old_max = g_cap_max;
    g_cap_buf = out;
    g_cap_len = 0;
    g_cap_max = max;
    Dispatch(line);
    int n = g_cap_len;
    g_cap_buf = old_buf;
    g_cap_len = old_len;
    g_cap_max = old_max;
    return n;
}

// ---------------------------------------------------------------------------
// Always-on companion service (USB CDC + native WiFi RPC)
// ---------------------------------------------------------------------------

void CompanionUsbInit(void)
{
    UsbDevInit(&UsbDevCdcSetupDesc);
}

static void __attribute__((noinline, section(".late"))) DispatchLine(const char* line, int conn)
{
    int old = g_reply_conn;
    g_reply_conn = conn;

    if (g_fsput.active)
    {
        if (conn != g_fsput.conn)
            Reply("ERR busy");
        else if (!StrNComp(line, "B ", 2))
            FsPutData(line + 2);
        else if (!StrComp(line, "."))
            FsPutFinish();
        else if (!StrComp(line, "FS ABORT"))
            FsPutAbort(True, "OK aborted");
        else
            Reply("ERR busy");
    }
    else if (g_putting && !g_put_uart)
    {
        PutLine(line);
    }
    else if (!g_putting)
    {
        Dispatch(line);
    }
    else
    {
        Reply("ERR busy");
    }

    g_reply_conn = old;
}

// Drain replies from the WiFi module, dispatch launcher work and service the
// credential/auto-connect and upload timeouts. Called every menu tick.
void CompanionServicePoll(void)
{
    NativeWifiAutoConnectPoll();

    char rep[CMP_LINE_MAX];
    while (NativeWifiPopReply(rep, sizeof(rep)))
    {
        if (rep[0] == '#' && rep[1] == 'C' && rep[2] == ' ')
        {
            int conn = 0;
            const char* p = rep + 3;
            while (*p >= '0' && *p <= '9') { conn = conn * 10 + (*p - '0'); p++; }
            while (*p == ' ') p++;
            if (*p) DispatchLine(p, conn);
        }
        else if (UsbDevCdcIsMounted())
        {
            int old = g_reply_conn;
            g_reply_conn = -1;
            UsbReply(rep);
            g_reply_conn = old;
        }
    }

    if (g_fsput.active && (u32)(Millis() - g_fsput.last_ms) > 30000u)
    {
        int old = g_reply_conn;
        g_reply_conn = g_fsput.conn;
        FsPutAbort(True, "ERR timeout");
        g_reply_conn = old;
    }
}

// Read pending USB CDC lines and run the normal command dispatcher. Called
// from the main menu and from submenus.
void CompanionPoll(void)
{
    static char line[CMP_LINE_MAX];
    static int len = 0;

    CompanionServicePoll();

    while (UsbDevCdcReadReady() > 0)
    {
        char c = (char)(u8)UsbDevCdcReadChar();
        if (c == '\r') continue;

        if (c == '\n')
        {
            line[len] = 0;
            DispatchLine(line, -1);
            len = 0;
            continue;
        }

        if (len < CMP_LINE_MAX - 1) line[len++] = c;
    }

    // A yanked cable must not leave the file open forever.
    if (g_fsput.active && g_fsput.conn < 0 && !UsbDevCdcIsMounted())
    {
        g_reply_conn = -1;
        FsPutAbort(False, NULL);
    }
}

#endif // LAUNCHER_HAS_COMPANION
