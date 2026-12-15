// ****************************************************************************
//
//                  PicoDeck — crash QR helpers
//
// ****************************************************************************

#include "../include.h"
#include "crashlog.h"
#include "qrcode.h"

#define CRASH_QR_PREFIX "https://pico.msuii.dev/crash?d="

static const char B64url[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static const char Prefix[] = CRASH_QR_PREFIX;

static int Put16(u8* p, int o, u32 v)
{
    p[o++] = (u8)(v & 0xFF);
    p[o++] = (u8)((v >> 8) & 0xFF);
    return o;
}

static int Put32(u8* p, int o, u32 v)
{
    p[o++] = (u8)(v & 0xFF);
    p[o++] = (u8)((v >> 8) & 0xFF);
    p[o++] = (u8)((v >> 16) & 0xFF);
    p[o++] = (u8)((v >> 24) & 0xFF);
    return o;
}

static Bool BuildUrl(const u8* p, int n, char* url, int max)
{
    int o = 0;
    for (int i = 0; Prefix[i]; i++)
    {
        if (o >= max - 1) return False;
        url[o++] = Prefix[i];
    }
    int need = ((n + 2) / 3) * 4 - ((n % 3) ? (3 - n % 3) : 0);
    if (o + need >= max) return False;
    for (int i = 0; i < n; i += 3)
    {
        u32 v = (u32)p[i] << 16;
        if (i + 1 < n) v |= (u32)p[i + 1] << 8;
        if (i + 2 < n) v |= (u32)p[i + 2];
        url[o++] = B64url[(v >> 18) & 63];
        url[o++] = B64url[(v >> 12) & 63];
        if (i + 1 < n) url[o++] = B64url[(v >> 6) & 63];
        if (i + 2 < n) url[o++] = B64url[v & 63];
    }
    url[o] = 0;
    return o <= 106;   // QR version 5-L byte mode limit
}

Bool CrashQrLauncherUrl(const sFatalFrame* f, char* url, int max)
{
    u8 p[50];
    int o = 0;
    p[o++] = 'L';
    p[o++] = (u8)LAUNCHER_VERSION_MAJOR;
    p[o++] = (u8)LAUNCHER_VERSION_MINOR;
    p[o++] = (u8)LAUNCHER_VERSION_PATCH;
    o = Put16(p, o, f ? (u32)f->irq : 0);

    u32 cfsr = *(volatile u32*)0xE000ED28u;
    u32 hfsr = *(volatile u32*)0xE000ED2Cu;
    u32 vals[11] = {
        f ? f->pc : 0, cfsr, hfsr,
        f ? f->r0 : 0, f ? f->r1 : 0, f ? f->r2 : 0, f ? f->r3 : 0,
        f ? f->r12 : 0, f ? f->lr : 0, f ? f->xpsr : 0, f ? f->sp : 0
    };
    for (int i = 0; i < 11; i++) o = Put32(p, o, vals[i]);
    return BuildUrl(p, o, url, max);
}

Bool CrashQrWifiUrl(u32 stage, char* url, int max)
{
    u8 p[3];
    p[0] = 'W';
    Put16(p, 1, stage);
    return BuildUrl(p, 3, url, max);
}

Bool CrashQrDraw(const char* text)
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
