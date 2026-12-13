// ****************************************************************************
//
//                  PicoDeck — credential manager
//
// ****************************************************************************

#include "../include.h"
#include "cred_app.h"
#include "theme.h"
#include "qrcode.h"

#define CRED_FILE   "/Conf/cred.txt"
#define CRED_TOKEN_LEN 64
#define CRED_URL_LEN   128
#define CRED_KEY_LEN   32

// HMAC key. Keep in sync with PICO_TOKEN_KEY on the storefront.
static const u8 g_credKey[CRED_KEY_LEN] = {
    0x1B, 0x26, 0x1D, 0xDA, 0xFD, 0x34, 0xFC, 0x7F,
    0x05, 0x66, 0x2F, 0x6A, 0x6A, 0x25, 0x4D, 0xDD,
    0x1C, 0xC2, 0xDD, 0x23, 0x8A, 0x50, 0x08, 0x60,
    0x75, 0x0E, 0xF8, 0x29, 0xAF, 0x5A, 0x4C, 0xD0,
};

// ---------------------------------------------------------------------------
// Token storage
// ---------------------------------------------------------------------------

// Only the current 44-character format is usable. A token left on the card
// by older firmware is treated as absent, so the UI offers to generate a new
// one instead of showing a token the server will reject.
static Bool CredValidToken(const char* t)
{
    if (StrLen(t) != 44) return False;

    const char* prefix = "PICO-DEV-";
    for (int i = 0; i < 9; i++)
        if (t[i] != prefix[i]) return False;

    for (int i = 9; i < 44; i++)
    {
        if (i == 17 || i == 26 || i == 35)
        {
            if (t[i] != '-') return False;
            continue;
        }
        char c = t[i];
        if (c >= 'a' && c <= 'f') c -= 32;
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return False;
    }
    return True;
}

static Bool CredLoad(char* out, int max)
{
    out[0] = 0;

    sFile f;
    FileInit(&f);
    if (!FileOpen(&f, CRED_FILE)) return False;

    char buf[128];
    int n = (int)FileRead(&f, buf, sizeof(buf) - 1);
    FileClose(&f);
    if (n <= 0) return False;
    buf[n] = 0;

    // Find a "token=..." line. Bounded so a short file cannot read past the
    // end of the buffer.
    int len = (int)StrLen(buf);
    int i = 0;
    while (i + 6 <= len)
    {
        Bool match = (buf[i]   == 't' || buf[i]   == 'T') &&
                     (buf[i+1] == 'o' || buf[i+1] == 'O') &&
                     (buf[i+2] == 'k' || buf[i+2] == 'K') &&
                     (buf[i+3] == 'e' || buf[i+3] == 'E') &&
                     (buf[i+4] == 'n' || buf[i+4] == 'N') &&
                     (buf[i+5] == '=');
        if (match)
        {
            i += 6;
            int o = 0;
            while (i < len && buf[i] != '\r' && buf[i] != '\n' && o < max - 1)
                out[o++] = buf[i++];
            out[o] = 0;
            return CredValidToken(out);
        }
        while (i < len && buf[i] != '\n') i++;
        i++;
    }
    return False;
}

static Bool CredSave(const char* token)
{
    if (!DiskAutoMount()) return False;
    DirCreate("/Conf");

    sFile f;
    FileInit(&f);
    FileDelete(CRED_FILE);
    if (!FileCreate(&f, CRED_FILE)) return False;
    Bool ok = (FileWrite(&f, "token=", 6) == 6);
    if (ok) ok = (FileWrite(&f, token, (u32)StrLen(token)) == (u32)StrLen(token));
    if (ok) ok = (FileWrite(&f, "\n", 1) == 1);
    FileClose(&f);
    DiskFlush();
    return ok;
}

// ---------------------------------------------------------------------------
// Token generation
// ---------------------------------------------------------------------------
//
// Token layout (32 hex digits, shown in four groups):
//
//     PICO-DEV-XXXXXXXX-XXXXXXXX-XXXXXXXX-XXXXXXXX
//              \______ nonce ____/  \_____ MAC ____/
//
// nonce = 8 random bytes, MAC = first 8 bytes of
// HMAC-SHA256(DEVICE_KEY, "picodev1:" || nonce).
//
// The server recomputes the MAC with the same key, so a random string that
// did not come from a device is rejected outright. The key is embedded in
// the firmware and is therefore extractable by anyone with the image; this
// is an authenticity speed bump, not a secret. To rotate it, change the key
// here and set PICO_TOKEN_KEY on the server to the same bytes.

#if USE_TRNG && !RP2040
// Collect one 192-bit block from the RP2350 true random number generator.
// Falls back to the other entropy sources on timeout or on RP2040.
static Bool CredTrngBits(u32* out6)
{
    TRNG_SrcSel(0);
    TRNG_SampleCnt(25);
    TRNG_EhrValidClr();
    TRNG_SrcEnable();
    for (int i = 0; i < 200; i++)
    {
        if (TRNG_Valid())
        {
            for (int j = 0; j < 6; j++) out6[j] = TRNG_Data(j);
            TRNG_SrcDisable();
            return True;
        }
        WaitMs(5);
    }
    TRNG_SrcDisable();
    return False;
}
#endif

static u64 CredSeed(void)
{
    u64 v = ((u64)Time() << 32) ^ (u64)Millis();

    // Ring oscillator: cheap entropy even on RP2040.
#if USE_ROSC
    v ^= ((u64)RoscRand32() << 32) ^ (u64)RoscRand32();
#endif

#if USE_TRNG && !RP2040
    u32 w[6];
    if (CredTrngBits(w))
    {
        v ^= ((u64)w[0] << 32) ^ w[1];
        v ^= ((u64)w[2] << 16) ^ w[3];
        v ^= ((u64)w[4] << 48) ^ ((u64)w[5] << 24);
    }
#endif

    v ^= 0x9E3779B97F4A7C15ull;
    if (v == 0) v = 0x123456789ABCDEFull;
    return v;
}

// xorshift64 over the mixed seed. Only used to expand the seed; the entropy
// comes from CredSeed().
static u32 CredRand(void)
{
    static u64 s = 0;
    if (s == 0) s = CredSeed();
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return (u32)(s >> 16);
}

static void CredHash(u8 out[32], const u8* data, int len)
{
    SHA256_Context ctx;
    SHA256_Init(&ctx);
    SHA256_AddBuf(&ctx, data, len);
    SHA256_Final(&ctx);
    memcpy(out, ctx.result, 32);
}

// HMAC-SHA256 with the embedded 32-byte device key (key is shorter than the
// 64-byte block size, so no pre-hashing is needed).
static void CredHmac(const u8* msg, int len, u8 out[32])
{
    u8 pad[64];
    u8 buf[96];
    u8 inner[32];

    memset(pad, 0x36, sizeof(pad));
    for (int i = 0; i < CRED_KEY_LEN; i++) pad[i] ^= g_credKey[i];
    memcpy(buf, pad, 64);
    memcpy(buf + 64, msg, len);
    CredHash(inner, buf, 64 + len);

    memset(pad, 0x5c, sizeof(pad));
    for (int i = 0; i < CRED_KEY_LEN; i++) pad[i] ^= g_credKey[i];
    memcpy(buf, pad, 64);
    memcpy(buf + 64, inner, 32);
    CredHash(out, buf, 96);
}

static void CredHex(const u8* in, int n, char* out)
{
    static const char* hex = "0123456789ABCDEF";
    for (int i = 0; i < n; i++)
    {
        out[2 * i]     = hex[in[i] >> 4];
        out[2 * i + 1] = hex[in[i] & 0xF];
    }
}

static void CredGenerate(char* out)
{
    u8 nonce[8];
    for (int i = 0; i < 8; i += 4)
    {
        u32 v = CredRand();
        nonce[i]     = (u8)(v >> 24);
        nonce[i + 1] = (u8)(v >> 16);
        nonce[i + 2] = (u8)(v >> 8);
        nonce[i + 3] = (u8)v;
    }

    u8 msg[17];
    memcpy(msg, "picodev1:", 9);
    memcpy(msg + 9, nonce, 8);

    u8 mac[32];
    CredHmac(msg, sizeof(msg), mac);

    char body[33];
    CredHex(nonce, 8, body);
    CredHex(mac, 8, body + 16);

    int n = 0;
    const char* prefix = "PICO-DEV-";
    for (int i = 0; prefix[i]; i++) out[n++] = prefix[i];
    for (int g = 0; g < 4; g++)
    {
        memcpy(out + n, body + g * 8, 8);
        n += 8;
        if (g < 3) out[n++] = '-';
    }
    out[n] = 0;
}

// ---------------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------------

static void CredTitle(const char* title)
{
    DrawClearCol(g_theme.menu_bg);
    DrawText2(title, (WIDTH - (int)StrLen(title) * FONTW * 2) / 2, 8,
              g_theme.menu_title);
    DrawRect(10, 28, WIDTH - 20, 1, g_theme.menu_dim);
}

static void CredShowToken(const char* token)
{
    CredTitle("CREDENTIAL MANAGER");

    DrawText("Register at pico.msuii.dev", 16, 38, g_theme.menu_text);

    char url[CRED_URL_LEN];
    int n = 0;
    const char* base = "https://pico.msuii.dev/register?token=";
    for (int i = 0; base[i] && n < CRED_URL_LEN - CRED_TOKEN_LEN - 2; i++)
        url[n++] = base[i];
    for (int i = 0; token[i] && n < CRED_URL_LEN - 1; i++) url[n++] = token[i];
    url[n] = 0;

    const u8* matrix = NULL;
    int size = 0;
    int y0 = 56;
    if (QrEncode(url, &matrix, &size))
    {
        int scale = 2;
        int px = size * scale;
        int x0 = (WIDTH - px) / 2;
        for (int r = 0; r < size; r++)
            for (int c = 0; c < size; c++)
                if (matrix[r * size + c])
                    DrawRect(x0 + c * scale, y0 + r * scale, scale, scale,
                             g_theme.menu_text);
        y0 += px + 8;
    }
    else
    {
        y0 += 16;
    }

    // 32 hex digits do not fit on one 320 px line at 8 px per character.
    // Draw "PICO-DEV-" plus the body split into two 16-digit rows.
    char body[33];
    int b = 0;
    for (int i = 0; token[i] && b < 32; i++)
        if (token[i] != '-') body[b++] = token[i];
    body[b] = 0;

    DrawText("PICO-DEV-", (WIDTH - 9 * FONTW) / 2, y0, g_theme.menu_dim);
    DrawText(body, (WIDTH - 16 * FONTW) / 2, y0 + 12, g_theme.ok_color);
    DrawText(body + 16, (WIDTH - 16 * FONTW) / 2, y0 + 24, g_theme.ok_color);
    DrawText("Scan, or type the token in.", 16, y0 + 42, g_theme.menu_dim);
    DrawText("A: new token   X: back", 10, 224, g_theme.menu_dim);
    DispUpdate();
}

static void CredNoToken(const char* note)
{
    CredTitle("CREDENTIAL MANAGER");
    DrawText("No token yet.", 16, 52, g_theme.menu_text);
    DrawText("A token lets you register a", 16, 80, g_theme.menu_text);
    DrawText("developer account at", 16, 94, g_theme.menu_text);
    DrawText("pico.msuii.dev.", 16, 108, g_theme.menu_text);
    DrawText("Each token works once.", 16, 136, g_theme.menu_dim);
    if (note) DrawText(note, 16, 158, g_theme.err_color);
    DrawText("A: generate   X: back", 10, 224, g_theme.menu_dim);
    DispUpdate();
}

static Bool CredConfirm(const char* token)
{
    CredTitle("CREDENTIAL MANAGER");
    DrawText("Replace this token?", 16, 56, g_theme.menu_text);
    DrawText(token, 16, 76, g_theme.menu_dim);
    DrawText("A registered token cannot be", 16, 104, g_theme.menu_dim);
    DrawText("used again, even if replaced.", 16, 118, g_theme.menu_dim);
    DrawText("A: replace   X: keep", 10, 224, g_theme.menu_dim);
    DispUpdate();

    while (1)
    {
        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(40); continue; }
        if (k == KEY_A) return True;
        if (k == KEY_X) return False;
    }
}

void CredentialRun(void)
{
    if (!DiskAutoMount())
    {
        CredTitle("CREDENTIAL MANAGER");
        DrawText("SD card not found.", 16, 80, g_theme.menu_text);
        DrawText("X: back", 10, 224, g_theme.menu_dim);
        DispUpdate();
        while (KeyGet() != KEY_X) WaitMs(40);
        return;
    }

    char token[CRED_TOKEN_LEN];
    Bool have = CredLoad(token, sizeof(token));
    const char* note = NULL;

    while (1)
    {
        if (have) CredShowToken(token);
        else      CredNoToken(note);

        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(30); continue; }
        if (k == KEY_X) return;

        if (k != KEY_A) continue;

        if (have && !CredConfirm(token))
        {
            note = NULL;
            continue;
        }

        char next[CRED_TOKEN_LEN];
        CredGenerate(next);
        if (CredSave(next))
        {
            for (int i = 0; i < CRED_TOKEN_LEN; i++) token[i] = next[i];
            have = True;
            note = NULL;
        }
        else
        {
            note = "Could not write /Conf/cred.txt.";
        }
    }
}
