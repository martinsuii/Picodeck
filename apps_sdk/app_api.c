// ****************************************************************************
//
//                    PicoPad custom app API (v1) — implementation
//
// ****************************************************************************

#include "include.h"
#include "../app_shared.h"
#include "../wifi_module/wifi_shared.h"
#include "qrcode.h"

#define CFG_BUF_LEN 1024

static char g_wifi_ip[16];
static char g_wifi_ssid[33];
static Bool g_usbHostMode = False;

// ---------------------------------------------------------------------------
// Handoff / identity
// ---------------------------------------------------------------------------

extern Bool __real_FileOpen(sFile* file, const char* path);
extern Bool __real_FileCreate(sFile* file, const char* path);
extern Bool __real_FileDelete(const char* path);
extern u32  __real_FileWrite(sFile* file, const void* buf, u32 num);
extern Bool __real_FileClose(sFile* file);
extern Bool AppFsPathReadable(const char* path);
extern Bool AppFsPathWritable(const char* path);

static const app_info_t* Info(void)
{
    const app_info_t* ai = (const app_info_t*)APP_INFO_ADDR;
    if (ai->magic != APP_INFO_MAGIC) return NULL;
    if (ai->api_version != APP_API_VERSION) return NULL;
    return ai;
}

const char* AppId(void)
{
    const app_info_t* ai = Info();
    return ai ? ai->id : "?";
}

uint32_t AppApiVersion(void) { return APP_API_VERSION; }

static const uint16_t g_default_theme[APP_TH_COUNT] = {
    RGBTO16(16, 16, 24),   // bg
    RGBTO16(32, 32, 48),   // panel
    COL_YELLOW,            // title
    COL_WHITE,             // text
    COL_GRAY,              // dim
    COL_CYAN,              // accent
    COL_GREEN,             // ok
    COL_YELLOW,            // warn
    COL_RED,               // err
    COL_WHITE,             // sel
    RGBTO16(60, 60, 90),   // hl
    RGBTO16(28, 28, 42),   // input_bg
    COL_GRAY,              // border
    RGBTO16(96, 96, 108),  // disabled
    RGBTO16(24, 24, 36),   // dialog_bg
    RGBTO16(24, 24, 36),   // toast_bg
    COL_GRAY,              // scrollbar
    COL_BLACK,             // shadow
    COL_BLACK,             // selected_text
    COL_WHITE,             // icon
};

const char* AppArgPath(void)
{
    const app_info_t* ai = Info();
    if (ai && ai->ext_magic == APP_INFO_EXT_MAGIC) return ai->arg_path;
    return "";
}

uint16_t AppTheme(int idx)
{
    const app_info_t* ai = Info();
    if (idx < 0 || idx >= APP_TH_COUNT) return COL_WHITE;
    if (ai && ai->ext_magic == APP_INFO_EXT_MAGIC)
    {
        if (idx < APP_TH_LEGACY_COUNT) return ai->theme[idx];
        if (ai->theme_magic == APP_THEME_MAGIC && idx < ai->theme_count)
            return ai->theme_ext[idx - APP_TH_LEGACY_COUNT];
    }
    return g_default_theme[idx];
}

uint32_t AppThemeVersion(void)
{
    const app_info_t* ai = Info();
    if (ai && ai->ext_magic == APP_INFO_EXT_MAGIC && ai->theme_magic == APP_THEME_MAGIC)
        return ai->theme_version;
    return 1;
}

int AppThemeCount(void)
{
    const app_info_t* ai = Info();
    if (ai && ai->ext_magic == APP_INFO_EXT_MAGIC && ai->theme_magic == APP_THEME_MAGIC)
        return ai->theme_count < APP_TH_COUNT ? ai->theme_count : APP_TH_COUNT;
    return APP_TH_LEGACY_COUNT;
}

const char* AppThemeName(void)
{
    const app_info_t* ai = Info();
    if (ai && ai->ext_magic == APP_INFO_EXT_MAGIC && ai->theme_name[0])
        return ai->theme_name;
    return "default";
}

const char* AppDataPath(void)
{
    const app_info_t* ai = Info();
    return ai ? ai->data_path : "";
}

// ---------------------------------------------------------------------------
// Exit / reboot / recovery
// ---------------------------------------------------------------------------

static __attribute__((noreturn)) void ResetNow(uint32_t scratch1, uint32_t scratch2)
{
    WATCHDOG_SCRATCH[0] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_EXIT] = scratch1;
    WATCHDOG_SCRATCH[APP_SCRATCH_RECOVERY] = scratch2;

    __asm volatile ("cpsid i" ::: "memory");
    WatchdogSetup(0, False);
    while (1) {}
}

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t resume;
    uint32_t snapshot;
    uint32_t size;
    uint32_t vector;
} LauncherApi;

static const LauncherApi* FindLauncherApi(void)
{
    for (uint32_t a = 0x100DF000u;
         a + sizeof(LauncherApi) <= 0x100FB000u; a += 4u)
    {
        const volatile uint32_t* w = (const volatile uint32_t*)a;
        if (w[0] != APP_LAUNCHER_MAGIC) continue;

        const LauncherApi* api = (const LauncherApi*)a;
        if (api->version != 1u) continue;
        if (api->resume < 0x100DF000u || api->resume >= 0x100FB000u) continue;
        if (api->snapshot != LAUNCHER_SNAPSHOT_ADDR) continue;
        if (api->size != LAUNCHER_SNAPSHOT_SIZE) continue;
        if (api->vector < 0x20000000u || api->vector >= 0x20039000u) continue;
        return api;
    }
    return 0;
}

void AppExit(void)
{
    if (g_usbHostMode) { UsbTerm(); g_usbHostMode = False; }

    // Preferred: restore the launcher's RAM and re-enter its menu without a
    // chip reset. The launcher writes the snapshot before every app launch.
    if (WATCHDOG_SCRATCH[APP_SCRATCH_SNAPSHOT] == APP_SNAPSHOT_VALID)
    {
        const LauncherApi* api = FindLauncherApi();
        if (api)
        {
            WATCHDOG_SCRATCH[APP_SCRATCH_SNAPSHOT] = 0;
            ((void (*)(void))api->resume)();
        }
    }

    // Fallback for an older launcher or a failed snapshot.
    ResetNow(APP_EXIT_MAGIC, 0);
}

void AppReboot(void)
{
    ResetNow(0, 0);
}

void AppRecovery(void)
{
    if (!AppPermission(APP_PERM_RECOVERY, "reboot into the recovery menu")) return;
    ResetNow(0, APP_RECOVERY_MAGIC);
}

void AppBootsel(void)
{
    if (!AppPermission(APP_PERM_BOOTSEL, "reboot into the USB bootloader")) return;
    reset_usb_boot(0, 0);
    while (1) {}
}

// ---------------------------------------------------------------------------
// Crash screens (with QR report URL, no SD card required)
// ---------------------------------------------------------------------------

#define BSOD_BG   RGBTO16(96, 0, 0)
#define BSOD_HDR  RGBTO16(48, 0, 0)
#define BSOD_DIM  RGBTO16(255, 190, 190)

#define CRASH_QR_PREFIX "https://pico.msuii.dev/crash?d="

static const char CrashB64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static int CrashPut16(u8* p, int o, u32 v)
{
    p[o++] = (u8)(v & 0xFF);
    p[o++] = (u8)((v >> 8) & 0xFF);
    return o;
}

static int CrashPut32(u8* p, int o, u32 v)
{
    p[o++] = (u8)(v & 0xFF);
    p[o++] = (u8)((v >> 8) & 0xFF);
    p[o++] = (u8)((v >> 16) & 0xFF);
    p[o++] = (u8)((v >> 24) & 0xFF);
    return o;
}

static Bool CrashUrl(const u8* p, int n, char* url, int max)
{
    const char* pre = CRASH_QR_PREFIX;
    int o = 0;
    for (int i = 0; pre[i]; i++)
    {
        if (o >= max - 1) return False;
        url[o++] = pre[i];
    }
    int need = ((n + 2) / 3) * 4 - ((n % 3) ? (3 - n % 3) : 0);
    if (o + need >= max) return False;
    for (int i = 0; i < n; i += 3)
    {
        u32 v = (u32)p[i] << 16;
        if (i + 1 < n) v |= (u32)p[i + 1] << 8;
        if (i + 2 < n) v |= (u32)p[i + 2];
        url[o++] = CrashB64[(v >> 18) & 63];
        url[o++] = CrashB64[(v >> 12) & 63];
        if (i + 1 < n) url[o++] = CrashB64[(v >> 6) & 63];
        if (i + 2 < n) url[o++] = CrashB64[v & 63];
    }
    url[o] = 0;
    return o <= 106;   // QR version 5-L byte mode limit
}

static int CrashPutId(u8* p, int o)
{
    const char* id = AppId();
    int i = 0;
    for (; i < 8 && id[i]; i++) p[o++] = (u8)id[i];
    while (i++ < 8) p[o++] = 0;
    return o;
}

static Bool AppBsodUrl(const char* title, const char* line1,
                       const char* line2, u32 code,
                       char* url, int max)
{
    u8 p[53];
    int o = 0;
    p[o++] = 'A';
    o = CrashPutId(p, o);
    o = CrashPut32(p, o, code);
    const char* parts[3] = { title, line1, line2 };
    for (int s = 0; s < 3; s++)
    {
        if (s > 0 && o < (int)sizeof(p)) p[o++] = 0x1F;
        if (parts[s])
        {
            const char* c = parts[s];
            while (*c && o < (int)sizeof(p)) p[o++] = (u8)*c++;
        }
    }
    return CrashUrl(p, o, url, max);
}

static Bool AppFatalUrl(const sFatalFrame* f, char* url, int max)
{
    u8 p[55];
    int o = 0;
    p[o++] = 'F';
    o = CrashPutId(p, o);
    o = CrashPut16(p, o, f ? (u32)f->irq : 0);
    u32 cfsr = *(volatile u32*)0xE000ED28u;
    u32 hfsr = *(volatile u32*)0xE000ED2Cu;
    u32 vals[11] = {
        f ? f->pc : 0, cfsr, hfsr,
        f ? f->r0 : 0, f ? f->r1 : 0, f ? f->r2 : 0, f ? f->r3 : 0,
        f ? f->r12 : 0, f ? f->lr : 0, f ? f->xpsr : 0, f ? f->sp : 0
    };
    for (int i = 0; i < 11; i++) o = CrashPut32(p, o, vals[i]);
    return CrashUrl(p, o, url, max);
}

static Bool CrashQrDraw(const char* text)
{
    const u8* m = NULL;
    int size = 0;
    if (!text || !QrEncode(text, &m, &size)) return False;

    const int scale = 4;
    const int total = size * scale;
    const int margin = 4 * scale;
    const int x0 = (WIDTH - total) / 2;
    int y0 = (HEIGHT - total) / 2 - 8;
    if (y0 < margin + 16) y0 = margin + 16;

    int wx = x0 - margin;
    int wy = y0 - margin;
    int ww = total + margin * 2;
    if (wx < 0 || wy < 0 || wx + ww > WIDTH || wy + ww > HEIGHT) return False;

    DispStartImg((u16)wx, (u16)(wx + ww), (u16)wy, (u16)(wy + ww));
    for (int py = 0; py < ww; py++)
    {
        for (int px = 0; px < ww; px++)
        {
            Bool dark = False;
            if (px >= margin && px < margin + total &&
                py >= margin && py < margin + total)
            {
                int r = (py - margin) / scale;
                int c = (px - margin) / scale;
                dark = m[r * size + c] != 0;
            }
            DispSendImg2(dark ? COL_BLACK : COL_WHITE);
        }
    }
    DispStopImg();
    return True;
}

static void BsodFill(u16 bg)
{
    for (int y = 0; y < HEIGHT; y += FONTH)
        DispDrawTextRow("", 0, y, COL_WHITE, bg);
}

static void BsodRow(int y, const char* text, u16 col, u16 bg)
{
    DispDrawTextRow(text, 8, y, col, bg);
}

static void BsodHeader(const char* title)
{
    BsodFill(BSOD_BG);
    for (int y = 0; y < 16; y += FONTH)
        DispDrawTextRow("", 0, y, COL_WHITE, BSOD_HDR);

    BsodRow(0, title, COL_WHITE, BSOD_HDR);
    DispDrawTextRow(":(", WIDTH - 24, 0, COL_WHITE, BSOD_HDR);
}

// Direct GPIO read: in a fault the SysTick key scan is dead.
static int BsodKey(void)
{
    if (GPIO_In(BTN_UP_PIN) == 0 && GPIO_In(BTN_X_PIN) == 0) return 3;
    if (GPIO_In(BTN_A_PIN) == 0) return 1;
    if (GPIO_In(BTN_X_PIN) == 0) return 2;
    if (GPIO_In(BTN_Y_PIN) == 0) return 4;
    return 0;
}

static void BsodQrScreen(const char* url)
{
    BsodHeader("CRASH QR");
    if (!url || !CrashQrDraw(url))
        BsodRow(100, "Could not build QR code.", COL_WHITE, BSOD_BG);
    BsodRow(220, "Scan  Y: back  A: menu  X: reboot", COL_WHITE, BSOD_BG);
}

static void BsodFooter(void)
{
    BsodRow(152, "A: launcher", COL_WHITE, BSOD_BG);
    BsodRow(168, "X: restart", COL_WHITE, BSOD_BG);
    BsodRow(184, "UP+X: recovery", COL_WHITE, BSOD_BG);
    BsodRow(200, "Y: crash QR code", COL_WHITE, BSOD_BG);
    BsodRow(224, "Press RESET if buttons do nothing", BSOD_DIM, BSOD_BG);
}

void AppBsod(const char* title, const char* line1,
             const char* line2, uint32_t code)
{
    SelFont8x8();
    DispBacklight(255);

    char url[112];
    Bool have_url = AppBsodUrl(title, line1, line2, code, url, sizeof(url));
    Bool qr = False;

    for (;;)
    {
        if (qr)
        {
            BsodQrScreen(have_url ? url : NULL);
        }
        else
        {
            BsodHeader(title ? title : "APP CRASH");

            char buf[40];
            strcpy(buf, "App: ");
            strcat(buf, AppId());
            BsodRow(24, buf, COL_WHITE, BSOD_BG);

            if (line1) BsodRow(40, line1, COL_WHITE, BSOD_BG);
            if (line2) BsodRow(56, line2, BSOD_DIM, BSOD_BG);

            strcpy(buf, "CODE ");
            DecHexNum(buf + 5, code, 8);
            BsodRow(80, buf, COL_WHITE, BSOD_BG);

            BsodFooter();
        }

        for (;;)
        {
            int k = BsodKey();
            if (k == 3) AppRecovery();
            if (k == 1) AppExit();
            if (k == 2) AppReboot();
            if (k == 4) { qr = !qr; break; }
            WaitMs(30);
        }
    }
}

// Called by the crt0 unhandled-IRQ path.
void FatalErrorMsg(sFatalFrame* f)
{
    __asm volatile ("cpsid i" ::: "memory");
    SelFont8x8();
    DispBacklight(255);

    char url[112];
    Bool have_url = AppFatalUrl(f, url, sizeof(url));
    Bool qr = False;

    u32 irq = f ? (u32)f->irq : 0;
    u32 pc  = f ? f->pc : 0;
    u32 cfsr = *(volatile u32*)0xE000ED28u;
    u32 hfsr = *(volatile u32*)0xE000ED2Cu;

    for (;;)
    {
        if (qr)
        {
            BsodQrScreen(have_url ? url : NULL);
        }
        else
        {
            BsodHeader("APP CRASH");

            char buf[48];
            strcpy(buf, "App: ");
            strcat(buf, AppId());
            BsodRow(24, buf, COL_WHITE, BSOD_BG);
            BsodRow(40, "Unhandled IRQ or hard fault", BSOD_DIM, BSOD_BG);

            strcpy(buf, "IRQ ");
            DecHexNum(buf + 4, irq, 2);
            strcat(buf, "   PC ");
            DecHexNum(buf + StrLen(buf), pc, 8);
            BsodRow(64, buf, COL_WHITE, BSOD_BG);

            strcpy(buf, "CFSR ");
            DecHexNum(buf + 5, cfsr, 8);
            BsodRow(80, buf, BSOD_DIM, BSOD_BG);

            strcpy(buf, "HFSR ");
            DecHexNum(buf + 5, hfsr, 8);
            BsodRow(96, buf, BSOD_DIM, BSOD_BG);

            BsodFooter();
        }

        for (;;)
        {
            int k = BsodKey();
            if (k == 3) AppRecovery();
            if (k == 1) AppExit();
            if (k == 2) AppReboot();
            if (k == 4) { qr = !qr; break; }
            WaitMs(30);
        }
    }
}

// ---------------------------------------------------------------------------
// Battery
// ---------------------------------------------------------------------------

int AppBatteryMv(void)
{
    const wifi_shared_t* sh = (const wifi_shared_t*)WIFI_SHARED_ADDR;
    if (sh->magic == WIFI_HDR_MAGIC) return (int)sh->battery_mv;
    return 0;
}

// ---------------------------------------------------------------------------
// Config (apps/<id>/config.ini)
// ---------------------------------------------------------------------------

static Bool FindKey(const char* buf, const char* key, char* out, int max)
{
    int klen = (int)StrLen(key);
    const char* p = buf;

    while (*p)
    {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        if (*p == '#' || *p == ';')
        {
            while (*p && *p != '\n') p++;
            continue;
        }

        Bool match = True;
        for (int i = 0; i < klen; i++)
            if (p[i] != key[i]) { match = False; break; }

        if (match)
        {
            const char* q = p + klen;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '=')
            {
                q++;
                while (*q == ' ' || *q == '\t') q++;
                int n = 0;
                while (*q && *q != '\r' && *q != '\n' && n < max - 1)
                    out[n++] = *q++;
                while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t')) n--;
                out[n] = 0;
                return True;
            }
        }
        while (*p && *p != '\n') p++;
    }
    return False;
}

static int ReadConfig(char* buf, int max)
{
    const app_info_t* ai = Info();
    if (!ai) return -1;

    sFile f;
    FileInit(&f);
    if (!__real_FileOpen(&f, ai->config_path)) { buf[0] = 0; return 0; }
    int n = (int)FileRead(&f, buf, (u32)(max - 1));
    __real_FileClose(&f);
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

int AppConfigRead(const char* key, char* out, int max)
{
    static char buf[CFG_BUF_LEN];
    if (!key || !out || max <= 0) return -1;
    if (ReadConfig(buf, sizeof(buf)) < 0) return -1;
    return FindKey(buf, key, out, max) ? (int)StrLen(out) : -1;
}

int AppConfigWrite(const char* key, const char* value)
{
    static char in[CFG_BUF_LEN];
    static char out[CFG_BUF_LEN];
    const app_info_t* ai = Info();
    if (!ai || !key || !value) return -1;

    int len = ReadConfig(in, sizeof(in));
    if (len < 0) len = 0;

    int o = 0;
    const char* p = in;
    int klen = (int)StrLen(key);

    // Copy every line except the old value of this key.
    while (*p && o < CFG_BUF_LEN - 1)
    {
        const char* line = p;
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
        int llen = (int)(p - line);

        Bool match = False;
        if (llen > klen)
        {
            match = True;
            for (int i = 0; i < klen; i++)
                if (line[i] != key[i]) { match = False; break; }
            const char* q = line + klen;
            while (*q == ' ' || *q == '\t') q++;
            if (*q != '=') match = False;
        }
        if (match) continue;

        if (o + llen > CFG_BUF_LEN - 1) break;
        memcpy(out + o, line, llen);
        o += llen;
    }

    // Append key=value
    int need = klen + (int)StrLen(value) + 2;
    if (o + need > CFG_BUF_LEN - 1) return -1;
    memcpy(out + o, key, klen); o += klen;
    out[o++] = '=';
    int vlen = (int)StrLen(value);
    memcpy(out + o, value, vlen); o += vlen;
    out[o++] = '\n';

    sFile f;
    FileInit(&f);
    __real_FileDelete(ai->config_path);
    if (!__real_FileCreate(&f, ai->config_path)) return -1;
    Bool ok = (__real_FileWrite(&f, out, (u32)o) == (u32)o);
    __real_FileClose(&f);
    return ok ? 0 : -1;
}

// ---------------------------------------------------------------------------
// Permissions
// ---------------------------------------------------------------------------

#define PERM_UNKNOWN 0xFFFFFFFFu

static u32 g_permCache = PERM_UNKNOWN;

static u32 PermLoad(void)
{
    if (g_permCache != PERM_UNKNOWN) return g_permCache;

    char buf[24];
    u32 v = 0;
    if (AppConfigRead("permissions", buf, sizeof(buf)) > 0)
    {
        for (const char* p = buf; *p >= '0' && *p <= '9'; p++)
            v = v * 10u + (u32)(*p - '0');
    }
    g_permCache = v;
    return v;
}

static void PermSave(u32 perms)
{
    u32 mask = perms;
    char out[16];
    int n = 0;
    if (perms == 0) out[n++] = '0';
    else
    {
        char rev[12];
        int r = 0;
        while (perms && r < (int)sizeof(rev)) { rev[r++] = (char)('0' + (perms % 10u)); perms /= 10u; }
        while (r > 0) out[n++] = rev[--r];
    }
    out[n] = 0;
    if (AppConfigWrite("permissions", out) == 0) g_permCache = mask;
    else g_permCache = PERM_UNKNOWN;
}

// Split one wrapped line off text. Returns characters consumed.
static int PermWrapLine(const char* text, int maxChars, char* out)
{
    int n = 0;
    int lastSpace = -1;
    while (text[n] && n < maxChars)
    {
        if (text[n] == ' ') lastSpace = n;
        n++;
    }
    int take = n;
    if (text[n] && lastSpace > 0) take = lastSpace;
    memcpy(out, text, (u32)take);
    out[take] = 0;
    while (text[take] == ' ') take++;
    return take;
}

// 0 = deny, 1 = allow once, 2 = allow and remember.
static int PermDialog(const char* reason)
{
    u16 panel  = AppTheme(APP_TH_PANEL);
    u16 border = AppTheme(APP_TH_ACCENT);
    u16 title  = AppTheme(APP_TH_TITLE);
    u16 text   = AppTheme(APP_TH_TEXT);
    u16 dim    = AppTheme(APP_TH_DIM);
    u16 ok     = AppTheme(APP_TH_OK);
    u16 err    = AppTheme(APP_TH_ERR);

    DrawRect(8, 48, WIDTH - 16, 144, border);
    DrawRect(10, 50, WIDTH - 20, 140, panel);
    DrawText2("PERMISSION", (WIDTH - 10 * FONTW * 2) / 2, 58, title);
    DrawText(AppId(), 20, 84, dim);

    const char* p = (reason && reason[0]) ? reason : "run this operation";
    int y = 102;
    for (int i = 0; i < 3 && *p; i++)
    {
        char line[64];
        p += PermWrapLine(p, 34, line);
        DrawText(line, 20, y, text);
        y += 12;
    }

    DrawText("A: allow (remember)", 20, 154, ok);
    DrawText("B: allow once", 20, 168, text);
    DrawText("X: deny", 20, 182, err);
    DispUpdate();

    while (1)
    {
        u8 k = KeyGet();
        if (k == KEY_A) return 2;
        if (k == KEY_B) return 1;
        if (k == KEY_X) return 0;
        WaitMs(30);
    }
}

int AppHasPermission(u32 perms)
{
    if (perms == 0) return 1;
    return (PermLoad() & perms) == perms;
}

int AppPermission(u32 perms, const char* reason)
{
    if (perms == 0) return 1;
    if (AppHasPermission(perms)) return 1;

    int r = PermDialog(reason);
    if (r == 0) return 0;
    if (r == 2) PermSave(PermLoad() | perms);
    return 1;
}

// ---------------------------------------------------------------------------
// USB
// ---------------------------------------------------------------------------

int AppUsbInit(const sUsbDevSetupDesc* desc)
{
    if (!desc) return -1;
    if (!AppPermission(APP_PERM_USB, "take over the USB port")) return -2;
    if (g_usbHostMode) { UsbTerm(); g_usbHostMode = False; }
    UsbDevInit(desc);
    return 0;
}

// ---------------------------------------------------------------------------
// USB host / mass storage
// ---------------------------------------------------------------------------

static int UsbMscAddr(void)
{
    for (u8 a = 1; a < USE_USB_HOST_DEVNUM; a++)
        if (MschMounted(a)) return (int)a;
    return -1;
}

int AppUsbHostInit(void)
{
    if (!AppPermission(APP_PERM_USB, "switch the USB port to host mode")) return -2;

    // Drop whatever the launcher or the app left in device mode.
    UsbTerm();
    UsbHostInit();
    g_usbHostMode = True;
    return 0;
}

void AppUsbHostExit(void)
{
    if (!g_usbHostMode) return;
    UsbTerm();
    g_usbHostMode = False;
}

int AppUsbMscPresent(void)
{
    if (UsbMscAddr() >= 0) return 1;

    // A configured device that has not answered READ CAPACITY yet: poke it.
    for (u8 a = 1; a < USE_USB_HOST_DEVNUM; a++) MschRetry(a);
    return (UsbMscAddr() >= 0) ? 1 : 0;
}

u32 AppUsbMscBlockCount(void)
{
    int a = UsbMscAddr();
    return (a >= 0) ? MschBlockCount((u8)a) : 0;
}

u32 AppUsbMscBlockSize(void)
{
    int a = UsbMscAddr();
    return (a >= 0) ? MschBlockSize((u8)a) : 0;
}

static int MscWait(u8 addr)
{
    u32 start = Time();
    while (MschBusy(addr))
    {
        if ((Time() - start) > 5000000u) return -4; // 5 s
        WaitMs(0);
    }
    return (MschError(addr) == 0) ? 0 : -2;
}

static int AppUsbMscXfer(u32 lba, void* buf, u32 count, Bool write)
{
    int a = UsbMscAddr();
    if (a < 0) return -1;
    u8 addr = (u8)a;
    if (MschBlockSize(addr) != 512) return -3;
    if (count == 0) return 0;

    // A capacity probe may still be in flight after AppUsbMscPresent().
    if (MschBusy(addr))
    {
        int w = MscWait(addr);
        if (w != 0) return w;
    }

    u8* p = (u8*)buf;
    while (count > 0)
    {
        u32 n = (count > 64u) ? 64u : count;
        Bool ok = write
            ? MschWrite(addr, lba, (u16)n, p)
            : MschRead(addr, lba, (u16)n, p);
        if (!ok) return -1;
        int r = MscWait(addr);
        if (r != 0) return r;

        lba += n;
        p += n * 512u;
        count -= n;
    }
    return 0;
}

int AppUsbMscRead(u32 lba, void* buf, u32 count)
{
    return AppUsbMscXfer(lba, buf, count, False);
}

int AppUsbMscWrite(u32 lba, const void* buf, u32 count)
{
    return AppUsbMscXfer(lba, (void*)buf, count, True);
}

// ---------------------------------------------------------------------------
// Flash (game/WiFi area only)
// ---------------------------------------------------------------------------

#define FLASH_APP_MIN 0x10000100u
#define FLASH_APP_MAX APP_SLOT_BASE

static wifi_shared_t* Sh(void);

static Bool FlashParkCore1(wifi_shared_t** out)
{
    wifi_shared_t* sh = Sh();
    *out = sh;
    if (!sh || !sh->ready) return True;

    sh->pause_req = 1;
    __asm volatile ("dmb" ::: "memory");
    for (int i = 0; i < 600; i++)
    {
        if (sh->paused) return True;
        WaitMs(5);
    }
    sh->pause_req = 0;
    return False;
}

static void FlashResumeCore1(wifi_shared_t* sh)
{
    if (!sh) return;
    sh->pause_req = 0;
    __asm volatile ("dmb" ::: "memory");
}

int AppFlashErase(u32 addr, u32 size)
{
    if (size == 0) return -1;
    if ((addr & 0xFFFu) || (size & 0xFFFu)) return -1;
    if (addr < FLASH_APP_MIN || addr >= FLASH_APP_MAX) return -1;
    if (size > FLASH_APP_MAX - addr) return -1;
    if (!AppPermission(APP_PERM_FLASH, "erase game or WiFi module flash")) return -2;

    wifi_shared_t* sh = NULL;
    if (!FlashParkCore1(&sh)) return -3;
    FlashErase(addr - 0x10000000u, size);
    FlashResumeCore1(sh);
    return 0;
}

int AppFlashWrite(u32 addr, const void* data, u32 size)
{
    if (!data || size == 0) return -1;
    if ((addr & 0xFFu) || (size & 0xFFu)) return -1;
    if (addr < FLASH_APP_MIN || addr >= FLASH_APP_MAX) return -1;
    if (size > FLASH_APP_MAX - addr) return -1;
    if (!AppPermission(APP_PERM_FLASH, "write game or WiFi module flash")) return -2;

    wifi_shared_t* sh = NULL;
    if (!FlashParkCore1(&sh)) return -3;
    FlashProgram(addr - 0x10000000u, (const u8*)data, size);
    FlashResumeCore1(sh);
    return 0;
}

// ---------------------------------------------------------------------------
// WiFi
// ---------------------------------------------------------------------------

#define MOD_HDR_BASE   0x10000100u
#define MOD_HDR_SCAN   0x50000u

static int ModuleFound(void)
{
    static int found = -1;
    if (found >= 0) return found;

    found = 0;
    for (u32 off = 0; off + sizeof(wifi_hdr_t) <= MOD_HDR_SCAN; off += 4)
    {
        const wifi_hdr_t* h = (const wifi_hdr_t*)(MOD_HDR_BASE + off);
        if (h->magic != WIFI_HDR_MAGIC) continue;
        if (h->version != WIFI_PROTO_VERSION) continue;
        if (h->shared != WIFI_SHARED_ADDR) continue;
        found = 1;
        break;
    }
    return found;
}

int AppWifiPresent(void) { return ModuleFound(); }

static wifi_shared_t* Sh(void)
{
    if (!ModuleFound()) return NULL;
    return (wifi_shared_t*)WIFI_SHARED_ADDR;
}

int AppWifiReady(void)
{
    wifi_shared_t* sh = Sh();
    if (!sh || sh->magic != WIFI_HDR_MAGIC) return 0;
    return (sh->ready && !sh->stopped && !sh->paused) ? 1 : 0;
}

int AppWifiLinkUp(void)
{
    wifi_shared_t* sh = Sh();
    return (AppWifiReady() && sh->link_up) ? 1 : 0;
}

const char* AppWifiIp(void)
{
    wifi_shared_t* sh = Sh();
    g_wifi_ip[0] = 0;
    if (sh)
    {
        for (int i = 0; i < 15; i++)
        {
            g_wifi_ip[i] = (char)sh->ip[i];
            if (!g_wifi_ip[i]) break;
        }
        g_wifi_ip[15] = 0;
    }
    return g_wifi_ip;
}

int AppWifiRssi(void)
{
    wifi_shared_t* sh = Sh();
    return sh ? (int)sh->rssi : 0;
}

const char* AppWifiSsid(void)
{
    wifi_shared_t* sh = Sh();
    g_wifi_ssid[0] = 0;
    if (sh)
    {
        for (int i = 0; i < 32; i++)
        {
            g_wifi_ssid[i] = (char)sh->ssid[i];
            if (!g_wifi_ssid[i]) break;
        }
        g_wifi_ssid[32] = 0;
    }
    return g_wifi_ssid;
}

static Bool WifiSend(const char* line)
{
    wifi_shared_t* sh = Sh();
    if (!sh) return False;

    uint32_t head = sh->cmd_head;
    if (head - sh->cmd_tail >= WIFI_CMD_SLOTS) return False;

    char* dst = sh->cmd[head & (WIFI_CMD_SLOTS - 1)];
    int i = 0;
    for (; line[i] && i < WIFI_LINE_MAX - 1; i++) dst[i] = line[i];
    dst[i] = 0;

    __asm volatile ("dmb" ::: "memory");
    sh->cmd_head = head + 1;
    return True;
}

int AppWifiScan(AppWifiNet* out, int max, uint32_t timeout_ms)
{
    wifi_shared_t* sh = Sh();
    if (!sh || !out || max <= 0) return -1;

    uint32_t gen = sh->scan_gen;
    if (!WifiSend("WIFI SCAN")) return -3;

    u32 start = Time() / 1000u;
    while ((Time() / 1000u - start) < timeout_ms)
    {
        if (sh->scan_gen != gen)
        {
            int n = (int)sh->scan_count;
            if (n > 16) n = 16;
            if (n > max) n = max;
            for (int i = 0; i < n; i++)
            {
                for (int j = 0; j < 32; j++)
                {
                    out[i].ssid[j] = (char)sh->scan_ssid[i][j];
                    if (!out[i].ssid[j]) break;
                }
                out[i].ssid[32] = 0;
                out[i].rssi = (int)sh->scan_rssi[i];
            }
            return n;
        }
        WaitMs(20);
    }
    return -2;
}

void AppWifiConnect(const char* ssid, const char* pass)
{
    if (!ssid) return;
    char line[WIFI_LINE_MAX];
    strcpy(line, "WIFI CONNECT ");
    int at = (int)StrLen(line);

    for (int i = 0; ssid[i] && at < WIFI_LINE_MAX - 2; i++) line[at++] = ssid[i];
    line[at++] = '|';
    if (pass)
        for (int i = 0; pass[i] && at < WIFI_LINE_MAX - 1; i++) line[at++] = pass[i];
    line[at] = 0;
    WifiSend(line);
}

void AppWifiDisconnect(void)
{
    WifiSend("WIFI CLEAR");
}

// ---------------------------------------------------------------------------
// HTTP GET
// ---------------------------------------------------------------------------

int AppHttpGet(const char* url, char* out, int max)
{
    wifi_shared_t* sh = Sh();
    if (!sh || !AppWifiReady() || !url || !out || max <= 0) return -1;
    if (!AppPermission(APP_PERM_NETWORK, "connect to the internet")) return -6;

    Bool is_http = (url[0] == 'h' && url[1] == 't' && url[2] == 't' &&
                    url[3] == 'p' && url[4] == ':' && url[5] == '/' && url[6] == '/');
    Bool is_https = (url[0] == 'h' && url[1] == 't' && url[2] == 't' &&
                     url[3] == 'p' && url[4] == 's' && url[5] == ':' &&
                     url[6] == '/' && url[7] == '/');
    if (!is_http && !is_https) return -2;
    if (StrLen(url) > WIFI_LINE_MAX - 12) return -3;

    char line[WIFI_LINE_MAX];
    strcpy(line, "HTTP GET ");
    strcat(line, url);

    sh->http_len = 0;
    sh->http_err = 0;
    sh->http_code = 0;
    __asm volatile ("dmb" ::: "memory");
    sh->http_state = 0;
    if (!WifiSend(line)) return -4;

    u32 start = Time() / 1000u;
    while ((Time() / 1000u - start) < 12000u)
    {
        uint32_t st = sh->http_state;
        if (st == 2)
        {
            int n = (int)sh->http_len;
            if (n > max) n = max;
            memcpy(out, (const void*)APP_NET_BUF_ADDR, (u32)n);
            return n;
        }
        if (st == 3) return -(int)sh->http_err;
        WaitMs(20);
    }
    return -5;
}


// ---------------------------------------------------------------------------
// Raw TCP sockets
// ---------------------------------------------------------------------------

int AppNetFeatures(void)
{
    if (!AppWifiReady()) return 0;
    return ((const wifi_shared_t*)WIFI_SHARED_ADDR)->net_features;
}

int AppNetState(int sock)
{
    if (!AppWifiReady() || sock < 0 || sock >= WIFI_NET_SOCKETS) return -1;
    return (int)((const wifi_shared_t*)WIFI_SHARED_ADDR)->net_state[sock];
}

int AppNetOpen(const char* host, int port)
{
    wifi_shared_t* sh = Sh();
    if (!sh || !AppWifiReady() || !host || !host[0]) return -1;
    if (!(sh->net_features & WIFI_NET_FEATURE_SOCKETS)) return -1;
    if (port <= 0 || port > 65535) return -1;
    if (StrLen(host) > 60) return -1;
    if (!AppPermission(APP_PERM_NETWORK, "open a network connection")) return -2;

    int sock = -1;
    for (int i = 0; i < WIFI_NET_SOCKETS; i++)
    {
        uint32_t st = sh->net_state[i];
        if (st == 0 || st == 4 || st == 5) { sock = i; break; }
    }
    if (sock < 0) return -1;

    sh->net_rx_len[sock] = 0;
    sh->net_tx_len[sock] = 0;
    sh->net_events[sock] = 0;
    sh->net_err[sock] = 0;
    __asm volatile ("dmb" ::: "memory");
    sh->net_state[sock] = 1;

    char line[WIFI_LINE_MAX];
    strcpy(line, "NET OPEN ");
    char num[8];
    DecNum(num, (u32)sock, 0);
    strcat(line, num);
    strcat(line, " ");
    strcat(line, host);
    strcat(line, ":");
    DecNum(num, (u32)port, 0);
    strcat(line, num);

    if (!WifiSend(line)) return -1;
    return sock;
}

int AppNetSend(int sock, const void* data, int len)
{
    wifi_shared_t* sh = Sh();
    if (!sh || !AppWifiReady() || sock < 0 || sock >= WIFI_NET_SOCKETS)
        return -1;
    if (len < 0 || len > (int)WIFI_NET_BUF_SIZE || !data) return -1;
    if (sh->net_state[sock] != 3) return -2;

    // Wait for a previous send to be consumed.
    u32 start = Time() / 1000u;
    while (sh->net_tx_len[sock] != 0 && (Time() / 1000u - start) < 2000u)
        WaitMs(10);
    if (sh->net_tx_len[sock] != 0) return -3;

    if (len > 0)
        memcpy((void*)WIFI_NET_TX(sock), data, (u32)len);
    __asm volatile ("dmb" ::: "memory");
    sh->net_tx_len[sock] = (u32)len;

    char line[32];
    strcpy(line, "NET SEND ");
    char num[8];
    DecNum(num, (u32)sock, 0);
    strcat(line, num);
    strcat(line, " ");
    DecNum(num, (u32)len, 0);
    strcat(line, num);
    if (!WifiSend(line))
    {
        sh->net_tx_len[sock] = 0;
        return -1;
    }

    start = Time() / 1000u;
    while (sh->net_tx_len[sock] != 0 && (Time() / 1000u - start) < 2000u)
        WaitMs(10);
    return (sh->net_tx_len[sock] == 0) ? 0 : -3;
}

int AppNetRecv(int sock, void* buf, int max)
{
    wifi_shared_t* sh = Sh();
    if (!sh || !AppWifiReady() || sock < 0 || sock >= WIFI_NET_SOCKETS ||
        !buf || max <= 0)
        return -1;

    u32 n = sh->net_rx_len[sock];
    if (n == 0) return 0;
    if (n > (u32)max) n = (u32)max;

    memcpy(buf, (const void*)WIFI_NET_RX(sock), n);
    __asm volatile ("dmb" ::: "memory");
    sh->net_rx_len[sock] = 0;
    return (int)n;
}

void AppNetClose(int sock)
{
    wifi_shared_t* sh = Sh();
    if (!sh || sock < 0 || sock >= WIFI_NET_SOCKETS) return;

    char line[24];
    strcpy(line, "NET CLOSE ");
    char num[8];
    DecNum(num, (u32)sock, 0);
    strcat(line, num);
    WifiSend(line);

    sh->net_rx_len[sock] = 0;
    sh->net_tx_len[sock] = 0;
    __asm volatile ("dmb" ::: "memory");
    sh->net_state[sock] = 0;
}

// ---------------------------------------------------------------------------
// Hotspot (module >= 1.4.0)
// ---------------------------------------------------------------------------

static char g_hotspot_ip[16];
static char g_hotspot_ssid[33];

int AppHotspotStart(const char* ssid, const char* pass)
{
    wifi_shared_t* sh = Sh();
    if (!sh || sh->magic != WIFI_HDR_MAGIC) return -1;
    if (!ssid || !ssid[0] || StrLen(ssid) > 32) return -2;
    if (pass && pass[0] && (StrLen(pass) < 8 || StrLen(pass) > 63)) return -2;
    if (!AppPermission(APP_PERM_NETWORK, "start a WiFi hotspot")) return -3;
    if (sh->ap_state == 2) return -4;

    char line[WIFI_LINE_MAX];
    strcpy(line, "HOTSPOT START ");
    int at = (int)StrLen(line);
    for (int i = 0; ssid[i] && at < WIFI_LINE_MAX - 2; i++) line[at++] = ssid[i];
    line[at++] = '|';
    if (pass)
        for (int i = 0; pass[i] && at < WIFI_LINE_MAX - 1; i++) line[at++] = pass[i];
    line[at] = 0;
    return WifiSend(line) ? 0 : -5;
}

void AppHotspotStop(void)
{
    WifiSend("HOTSPOT STOP");
}

int AppHotspotState(void)
{
    wifi_shared_t* sh = Sh();
    return sh ? (int)sh->ap_state : 0;
}

int AppHotspotClients(void)
{
    wifi_shared_t* sh = Sh();
    return sh ? (int)sh->ap_clients : 0;
}

const char* AppHotspotIp(void)
{
    wifi_shared_t* sh = Sh();
    g_hotspot_ip[0] = 0;
    if (sh)
    {
        for (int i = 0; i < (int)sizeof(g_hotspot_ip) - 1; i++)
        {
            g_hotspot_ip[i] = (char)sh->ap_ip[i];
            if (!g_hotspot_ip[i]) break;
        }
        g_hotspot_ip[sizeof(g_hotspot_ip) - 1] = 0;
    }
    return g_hotspot_ip;
}

const char* AppHotspotSsid(void)
{
    wifi_shared_t* sh = Sh();
    g_hotspot_ssid[0] = 0;
    if (sh)
    {
        for (int i = 0; i < (int)sizeof(g_hotspot_ssid) - 1; i++)
        {
            g_hotspot_ssid[i] = (char)sh->ap_ssid[i];
            if (!g_hotspot_ssid[i]) break;
        }
        g_hotspot_ssid[sizeof(g_hotspot_ssid) - 1] = 0;
    }
    return g_hotspot_ssid;
}

// ---------------------------------------------------------------------------
// Game host (module >= 1.5.0)
// ---------------------------------------------------------------------------

static char g_host_ip[16];
static char g_host_ssid[33];

static void HostCopyStr(const volatile char* src, char* dst, int max)
{
    int i = 0;
    for (; i < max - 1; i++)
    {
        dst[i] = (char)src[i];
        if (!dst[i]) return;
    }
    dst[max - 1] = 0;
}

int AppHostFeatures(void)
{
    wifi_shared_t* sh = Sh();
    return sh ? (int)sh->host_features : 0;
}

int AppHostState(void)
{
    wifi_shared_t* sh = Sh();
    return sh ? (int)sh->host_state : 0;
}

int AppHostClients(void)
{
    wifi_shared_t* sh = Sh();
    return sh ? (int)sh->host_clients : 0;
}

const char* AppHostIp(void)
{
    wifi_shared_t* sh = Sh();
    g_host_ip[0] = 0;
    if (sh) HostCopyStr(sh->host_ip, g_host_ip, sizeof(g_host_ip));
    return g_host_ip;
}

const char* AppHostSsid(void)
{
    wifi_shared_t* sh = Sh();
    g_host_ssid[0] = 0;
    if (sh) HostCopyStr(sh->host_ssid, g_host_ssid, sizeof(g_host_ssid));
    return g_host_ssid;
}

int AppHostStart(const char* ssid, const char* pass,
                 const void* html, uint32_t html_len,
                 void* snap, uint32_t stride, uint32_t max,
                 void* conns, uint32_t conns_bytes)
{
    wifi_shared_t* sh = Sh();
    if (!sh) return -1;
    if (!ssid || !ssid[0] || !html || !html_len || !snap || !conns) return -2;
    if (!stride || !max || stride < max) return -2;
    if (conns_bytes < WIFI_HOST_CONN_BYTES) return -2;

    // Mark the table as live. The module checks this every poll; if the app
    // exits or crashes and the launcher restores its RAM, the magic is gone
    // and the module stops the host instead of touching launcher memory.
    volatile uint32_t* connhdr = (volatile uint32_t*)conns;
    connhdr[0] = WIFI_HOST_CONN_MAGIC;
    connhdr[1] = connhdr[1] + 1;

    char line[WIFI_LINE_MAX];
    char num[16];

    strcpy(line, "HOST SET ");
    DecUNum(num, (u32)(uint32_t)(uintptr_t)html, 0);
    strcat(line, num); strcat(line, " ");
    DecUNum(num, html_len, 0);
    strcat(line, num); strcat(line, " ");
    DecUNum(num, (u32)(uint32_t)(uintptr_t)snap, 0);
    strcat(line, num); strcat(line, " ");
    DecUNum(num, stride, 0);
    strcat(line, num); strcat(line, " ");
    DecUNum(num, max, 0);
    strcat(line, num); strcat(line, " ");
    DecUNum(num, (u32)(uint32_t)(uintptr_t)conns, 0);
    strcat(line, num); strcat(line, " ");
    DecUNum(num, conns_bytes, 0);
    strcat(line, num);
    if (!WifiSend(line)) return -3;

    strcpy(line, "HOST START ");
    int at = (int)strlen(line);
    for (int i = 0; ssid[i] && at < WIFI_LINE_MAX - 2; i++) line[at++] = ssid[i];
    line[at++] = '|';
    if (pass)
        for (int i = 0; pass[i] && at < WIFI_LINE_MAX - 1; i++) line[at++] = pass[i];
    line[at] = 0;
    if (!WifiSend(line)) return -3;
    return 0;
}

void AppHostStop(void)
{
    WifiSend("HOST STOP");
}

void AppHostKick(int slot)
{
    char line[24];
    char num[8];
    strcpy(line, "HOST KICK ");
    DecUNum(num, (u32)slot, 0);
    strcat(line, num);
    WifiSend(line);
}

int AppHostBroadcast(const char* json)
{
    wifi_shared_t* sh = Sh();
    if (!sh || !json) return -1;

    u32 len = (u32)strlen(json);
    u32 stride = sh->host_snap_stride;
    u32 max = sh->host_snap_max;
    u32 addr = sh->host_snap_addr;
    if (!stride || !addr || len > max || len > stride) return -2;

    u32 seq = sh->host_snap_seq;
    u32 ack = sh->host_snap_ack;
    if (seq - ack >= 4) return -3;     // all four buffers still in flight

    // The published sequence number is seq+1, and the module reads the slot
    // (host_snap_seq & 3). Write the slot that the new sequence will name.
    char* base = (char*)(uintptr_t)(addr + ((seq + 1u) & 3u) * stride);
    memcpy(base, json, len);
    __asm volatile ("dmb" ::: "memory");
    sh->host_snap_len = len;
    __asm volatile ("dmb" ::: "memory");
    sh->host_snap_seq = seq + 1;
    return 0;
}

int AppHostSynced(void)
{
    wifi_shared_t* sh = Sh();
    if (!sh) return 1;
    uint32_t seq = sh->host_snap_seq;
    uint32_t ack = sh->host_snap_ack;
    return (int32_t)(ack - seq) >= 0;
}

int AppHostPollEvent(AppHostEvent* out)
{
    wifi_shared_t* sh = Sh();
    if (!sh || !out) return 0;

    u32 tail = sh->host_ev_tail;
    if (tail == sh->host_ev_head) return 0;

    const wifi_host_ev_t* e = &sh->host_ev[tail % WIFI_HOST_EV_SLOTS];
    out->type = e->type;
    out->slot = e->slot;
    HostCopyStr(e->ip, out->ip, sizeof(out->ip));

    __asm volatile ("dmb" ::: "memory");
    sh->host_ev_tail = tail + 1;
    return 1;
}

int AppHostReadInput(AppHostInput* out)
{
    wifi_shared_t* sh = Sh();
    if (!sh || !out) return 0;

    u32 tail = sh->host_in_tail;
    if (tail == sh->host_in_head) return 0;

    const wifi_host_in_t* e = &sh->host_in[tail % WIFI_HOST_IN_SLOTS];
    out->slot = e->slot;
    int n = e->len;
    if (n > APP_HOST_IN_MAX) n = APP_HOST_IN_MAX;
    out->len = n;
    for (int i = 0; i < n; i++) out->data[i] = e->data[i];
    out->data[n] = 0;

    __asm volatile ("dmb" ::: "memory");
    sh->host_in_tail = tail + 1;
    return 1;
}

// ---------------------------------------------------------------------------
// AppToast / AppFilePicker
// ---------------------------------------------------------------------------

void AppToast(const char* text, uint32_t duration_ms)
{
    if (!text || !text[0]) return;
    if (duration_ms == 0) duration_ms = 1600;
    if (duration_ms > 5000) duration_ms = 5000;

    char lines[3][40];
    int nlines = 0;
    const char* p = text;
    int max_chars = (WIDTH - 44) / FONTW;
    if (max_chars > 38) max_chars = 38;
    while (*p && nlines < 3)
    {
        while (*p == ' ' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        int n = 0;
        while (p[n] && p[n] != '\n' && p[n] != '\r' && n < max_chars) n++;
        int take = n;
        while (take > 0 && p[take] != 0 && p[take] != ' ' && p[take] != '\n' && p[take] != '\r')
            take--;
        if (take <= 0) take = n;
        if (take > (int)sizeof(lines[0]) - 1) take = (int)sizeof(lines[0]) - 1;
        memcpy(lines[nlines], p, (u32)take);
        lines[nlines][take] = 0;
        nlines++;
        p += take;
    }
    if (nlines == 0) return;

    int h = 10 + nlines * 10;
    int y = HEIGHT - 16 - h;
    DrawRect(10, y, WIDTH - 20, h, AppTheme(APP_TH_PANEL));
    DrawFrame(10, y, WIDTH - 20, h, AppTheme(APP_TH_ACCENT));
    for (int i = 0; i < nlines; i++)
        DrawText(lines[i], 20, y + 5 + i * 10, AppTheme(APP_TH_TEXT));
    DispUpdate();
    WaitMs(duration_ms);
}

typedef struct {
    char name[24];
    u8 is_dir;
} AppPickEntry;

static AppPickEntry g_pick[32];
static int g_pick_count;
static char g_pick_path[128];

static void AppPickLoad(const char* dir, const char* ext)
{
    g_pick_count = 0;
    strncpy(g_pick_path, dir, sizeof(g_pick_path) - 1);
    g_pick_path[sizeof(g_pick_path) - 1] = 0;
    if (g_pick_path[0] != '/') strcpy(g_pick_path, "/");

    if (strcmp(g_pick_path, "/") != 0)
    {
        strcpy(g_pick[0].name, "..");
        g_pick[0].is_dir = 1;
        g_pick_count = 1;
    }

    sFile find;
    sFileInfo info;

    FileInit(&find);
    if (FindOpen(&find, g_pick_path))
    {
        while (FindNext(&find, &info, ATTR_DIR_MASK, "*") && g_pick_count < 32)
        {
            if (info.namelen == 0 || info.name[0] == '.') continue;
            if (!(info.attr & ATTR_DIR)) continue;
            int n = info.namelen; if (n > 23) n = 23;
            memcpy(g_pick[g_pick_count].name, info.name, (u32)n);
            g_pick[g_pick_count].name[n] = 0;
            g_pick[g_pick_count].is_dir = 1;
            g_pick_count++;
        }
        FindClose(&find);
    }

    FileInit(&find);
    if (!FindOpen(&find, g_pick_path)) return;
    while (FindNext(&find, &info, ATTR_ARCH, "*") && g_pick_count < 32)
    {
        if (info.namelen == 0 || info.name[0] == '.') continue;
        if (info.attr & ATTR_DIR) continue;
        if (ext && ext[0])
        {
            const char* dot = NULL;
            for (int i = 0; i < info.namelen; i++)
                if (info.name[i] == '.') dot = info.name + i;
            if (!dot) continue;
            int k = 0;
            while (ext[k] && dot[1 + k])
            {
                char c = dot[1 + k];
                char want = ext[k];
                if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
                if (want >= 'a' && want <= 'z') want = (char)(want - 'a' + 'A');
                if (c != want) break;
                k++;
            }
            if (ext[k] || dot[1 + k]) continue;
        }
        int n = info.namelen; if (n > 23) n = 23;
        memcpy(g_pick[g_pick_count].name, info.name, (u32)n);
        g_pick[g_pick_count].name[n] = 0;
        g_pick[g_pick_count].is_dir = 0;
        g_pick_count++;
    }
    FindClose(&find);
}

// Returns -1 cancel, -2 "use this folder" (save mode), or a file index.
static int AppPickChoose(const char* ext, int save_mode, int sel)
{
    while (1)
    {
        int rows = g_pick_count + (save_mode ? 1 : 0);
        if (rows <= 0)
        {
            DrawClearCol(AppTheme(APP_TH_BG));
            DrawText2(save_mode ? "Save to folder" : "Open file", 10, 10,
                      AppTheme(APP_TH_TITLE));
            DrawText("No files here.", 12, 70, AppTheme(APP_TH_DIM));
            DrawText("X: back", 12, HEIGHT - 14, AppTheme(APP_TH_DIM));
            DispUpdate();
            while (1)
            {
                u8 k = KeyGet();
                if (k == KEY_X) return -1;
                WaitMs(20);
            }
        }
        if (sel < 0) sel = rows - 1;
        if (sel >= rows) sel = 0;

        DrawClearCol(AppTheme(APP_TH_BG));
        DrawText2(save_mode ? "Save to folder" : "Open file", 10, 10,
                  AppTheme(APP_TH_TITLE));
        DrawRect(10, 34, WIDTH - 20, 1, AppTheme(APP_TH_DIM));
        DrawText(g_pick_path, 10, 42, AppTheme(APP_TH_DIM));

        int top = sel - 7;
        if (top < 0) top = 0;
        for (int i = 0; i < 8; i++)
        {
            int idx = top + i;
            if (idx >= rows) break;
            int y = 62 + i * 17;
            if (idx == sel)
                DrawRect(8, y - 2, WIDTH - 16, FONTH + 4, AppTheme(APP_TH_HL));
            char buf[40];
            const char* label;
            if (save_mode && idx == 0)
                label = "[ Use this folder ]";
            else
            {
                int ei = idx - (save_mode ? 1 : 0);
                if (g_pick[ei].is_dir)
                {
                    strcpy(buf, "[");
                    strncat(buf, g_pick[ei].name, sizeof(buf) - 4);
                    strcat(buf, "]");
                }
                else
                {
                    strncpy(buf, g_pick[ei].name, sizeof(buf) - 1);
                    buf[sizeof(buf) - 1] = 0;
                }
                label = buf;
            }
            DrawText(label, 18, y, idx == sel ? AppTheme(APP_TH_SEL) : AppTheme(APP_TH_TEXT));
        }
        DrawText("A: select  X: cancel", 10, HEIGHT - 14, AppTheme(APP_TH_DIM));
        DispUpdate();

        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }
        if (k == KEY_X) return -1;
        if (k == KEY_UP) { sel = (sel + rows - 1) % rows; continue; }
        if (k == KEY_DOWN) { sel = (sel + 1) % rows; continue; }
        if (k != KEY_A) continue;

        if (save_mode && sel == 0) return -2;
        int ei = sel - (save_mode ? 1 : 0);
        if (ei < 0 || ei >= g_pick_count) continue;
        if (g_pick[ei].is_dir)
        {
            char next[128];
            if (!strcmp(g_pick[ei].name, ".."))
            {
                int len = (int)StrLen(g_pick_path);
                while (len > 1 && g_pick_path[len - 1] != '/') len--;
                if (len > 1) len--;
                if (len < 1) len = 1;
                memcpy(next, g_pick_path, (u32)len);
                next[len] = 0;
            }
            else
            {
                int n = (int)StrLen(g_pick_path);
                strncpy(next, g_pick_path, sizeof(next) - 1);
                next[sizeof(next) - 1] = 0;
                if (n > 1) strncat(next, "/", sizeof(next) - StrLen(next) - 1);
                strncat(next, g_pick[ei].name, sizeof(next) - StrLen(next) - 1);
            }
            if (save_mode ? !AppFsPathWritable(next) : !AppFsPathReadable(next))
                continue;
            AppPickLoad(next, ext);
            sel = 0;
            continue;
        }
        if (!save_mode) return ei;
    }
}

int AppFilePicker(const char* start_dir, const char* ext, int mode,
                  const char* suggested_name, char* out_path, int out_size)
{
    if (!out_path || out_size < 2) return -1;
    out_path[0] = 0;
    if (!DiskValid())
    {
        SDInit();
        DiskAutoMount();
    }
    if (!DiskValid()) return -2;

    const char* dir = (start_dir && start_dir[0]) ? start_dir : "/";
    if (mode == APP_FILE_SAVE)
    {
        DirCreate(AppDataPath());
        if (!AppFsPathWritable(dir)) dir = AppDataPath();
    }
    AppPickLoad(dir, ext);

    if (mode == APP_FILE_SAVE)
    {
        int sel = AppPickChoose(ext, 1, 0);
        if (sel == -1) return 0;
        if (sel != -2) return 0;
        const char* name = (suggested_name && suggested_name[0]) ? suggested_name : "FILE.BIN";
        // Validate an 8.3-safe file name (no path separators or wildcards).
        int base_len = 0, ext_len = 0, seen_dot = 0;
        for (int i = 0; name[i]; i++)
        {
            char c = name[i];
            if (c == '/' || c == '\\' || c == ':' || c == '*' ||
                c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
                return -4;
            if (c == '.')
            {
                if (seen_dot) return -4;
                seen_dot = 1;
                continue;
            }
            if (seen_dot) ext_len++; else base_len++;
            if (ext_len > 3 || base_len > 8) return -4;
        }
        if (base_len == 0 || (seen_dot && ext_len == 0)) return -4;
        int n = (int)StrLen(g_pick_path);
        if (n + 1 + (int)StrLen(name) >= out_size) return -3;
        strcpy(out_path, g_pick_path);
        if (n > 1) strcat(out_path, "/");
        strncat(out_path, name, (size_t)(out_size - StrLen(out_path) - 1));
        return 1;
    }

    int sel = AppPickChoose(ext, 0, 0);
    if (sel < 0) return 0;
    if (sel >= g_pick_count) return 0;
    int n = (int)StrLen(g_pick_path);
    if (n + 1 + (int)StrLen(g_pick[sel].name) >= out_size) return -3;
    strcpy(out_path, g_pick_path);
    if (n > 1) strcat(out_path, "/");
    strncat(out_path, g_pick[sel].name, (size_t)(out_size - StrLen(out_path) - 1));
    return 1;
}
