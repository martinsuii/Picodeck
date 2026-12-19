// ****************************************************************************
//
//                  PicoDeck — shared store networking
//
// ****************************************************************************

#include "../include.h"
#include "store_net.h"
#include "native_wifi.h"
#include "settings.h"

Bool StoreBuildUrl(char* out, int max, const char* suffix)
{
    const char* base = SettingsStoreBase();
    int n = 0;
    if (!out || max <= 0) return False;
    for (int i = 0; base[i] && n < max - 1; i++) out[n++] = base[i];
    if (suffix)
        for (int i = 0; suffix[i] && n < max - 1; i++) out[n++] = suffix[i];
    out[n] = 0;
    return True;
}

static void StoreCopy(char* dst, const char* src, int max)
{
    int i = 0;
    if (max <= 0) return;
    for (; src[i] && i < max - 1; i++) dst[i] = src[i];
    dst[i] = 0;
}

static void StoreAppend(char* dst, int max, const char* src)
{
    int n = (int)StrLen(dst);
    int i = 0;
    if (n >= max - 1) return;
    while (src[i] && n < max - 1) dst[n++] = src[i++];
    dst[n] = 0;
}

static int StoreParseInt(const char* s)
{
    int v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v;
}

// Strip the HTTP status line and headers. Returns the body pointer, or NULL
// when the response does not contain a complete header block.
static const char* StoreBody(const char* buf, int len, int* outLen)
{
    for (int i = 0; i + 3 < len; i++)
    {
        if (buf[i] == '\r' && buf[i+1] == '\n' &&
            buf[i+2] == '\r' && buf[i+3] == '\n')
        {
            *outLen = len - i - 4;
            return buf + i + 4;
        }
    }
    *outLen = 0;
    return NULL;
}

// Parse the HTTP status code (200, 404, ...). 0 when the response is not HTTP.
static int StoreStatus(const char* buf, int len)
{
    if (!buf || len < 12 || memcmp(buf, "HTTP/", 5) != 0) return 0;

    int i = 5;
    while (i < len && buf[i] != ' ') i++;
    if (i + 3 >= len) return 0;

    char a = buf[i + 1], b = buf[i + 2], c = buf[i + 3];
    if (a < '1' || a > '5' || b < '0' || b > '9' || c < '0' || c > '9')
        return 0;
    return (a - '0') * 100 + (b - '0') * 10 + (c - '0');
}

#define STORE_CHUNK_BYTES    3072u   // must match storefront/lib/publish.js
#define STORE_FETCH_ATTEMPTS 3

int StoreFetchIndex(const char* index_url, StoreItem* out, int max)
{
    if (!index_url || !out || max <= 0) return 0;

    int len = 0;
    const char* buf = NULL;
    for (int attempt = 0; attempt < STORE_FETCH_ATTEMPTS; attempt++)
    {
        len = 0;
        buf = NativeWifiHttpGet(index_url, &len);
        if (buf && len > 0 && StoreStatus(buf, len) == 200) break;
        buf = NULL;
        if (attempt + 1 < STORE_FETCH_ATTEMPTS)
            WaitMs(120u * (u32)(attempt + 1));
    }
    if (!buf) return 0;

    int bodyLen = 0;
    const char* body = StoreBody(buf, len, &bodyLen);
    if (!body || bodyLen <= 0) return 0;

    int count = 0;
    int i = 0;
    while (i < bodyLen && count < max)
    {
        int e = i;
        while (e < bodyLen && body[e] != '\r' && body[e] != '\n') e++;

        if (e > i && body[i] != '#')
        {
            char f[5][48];
            int fi = 0;
            int p = i;
            while (fi < 5 && p < e)
            {
                int n = 0;
                while (p < e && body[p] != '|' && n < 47)
                    f[fi][n++] = body[p++];
                f[fi][n] = 0;
                fi++;
                if (p < e && body[p] == '|') p++;
            }
            if (fi >= 2 && f[0][0])
            {
                StoreItem* it = &out[count++];
                StoreCopy(it->id, f[0], STORE_ID_LEN);
                StoreCopy(it->version, fi > 1 ? f[1] : "", STORE_VER_LEN);
                it->size = (u32)StoreParseInt(fi > 2 ? f[2] : "0");
                StoreCopy(it->url, fi > 3 ? f[3] : "", STORE_URL_LEN);
                StoreCopy(it->name, fi > 4 ? f[4] : f[0], STORE_NAME_LEN);
            }
        }

        i = e;
        while (i < bodyLen && (body[i] == '\r' || body[i] == '\n')) i++;
    }

    return count;
}

Bool StoreDownloadChunks(const char* base_url, const StoreItem* item,
                         const char* dest_path,
                         void (*progress)(u32 done, u32 total))
{
    if (!base_url || !item || !dest_path) return False;
    if (item->size == 0 || item->size > 1024u * 1024u || !item->url[0])
        return False;

    sFile f;
    FileInit(&f);
    FileDelete(dest_path);
    if (!FileCreate(&f, dest_path)) return False;

    u32 done = 0;
    int chunk = 0;

    // 400 chunks is 1.2 MB: well past the package limit.
    while (done < item->size && chunk < 400)
    {
        u32 remaining = item->size - done;
        u32 expected = remaining < STORE_CHUNK_BYTES ? remaining : STORE_CHUNK_BYTES;
        Bool wrote = False;

        // A single lost packet / DNS stall used to abort the whole install.
        // Retry the chunk a few times before giving up.
        for (int attempt = 0; attempt < STORE_FETCH_ATTEMPTS && !wrote; attempt++)
        {
            char url[192];
            StoreCopy(url, base_url, sizeof(url));
            StoreAppend(url, sizeof(url), item->url);
            StoreAppend(url, sizeof(url), ".");
            int l = (int)StrLen(url);
            if (l + 3 >= (int)sizeof(url)) break;
            url[l]     = (char)('0' + (chunk / 100) % 10);
            url[l + 1] = (char)('0' + (chunk / 10) % 10);
            url[l + 2] = (char)('0' + chunk % 10);
            url[l + 3] = 0;

            int len = 0;
            const char* buf = NativeWifiHttpGet(url, &len);
            if (!buf || len <= 0)
            {
                if (attempt + 1 < STORE_FETCH_ATTEMPTS)
                    WaitMs(150u * (u32)(attempt + 1));
                continue;
            }

            int status = StoreStatus(buf, len);
            if (status == 404) break;
            if (status != 200)
            {
                if (attempt + 1 < STORE_FETCH_ATTEMPTS)
                    WaitMs(150u * (u32)(attempt + 1));
                continue;
            }

            int bodyLen = 0;
            const char* body = StoreBody(buf, len, &bodyLen);
            if (!body || (u32)bodyLen != expected)
            {
                // Short/truncated chunk (or a stale server chunk size).
                if (attempt + 1 < STORE_FETCH_ATTEMPTS)
                    WaitMs(150u * (u32)(attempt + 1));
                continue;
            }

            if (FileWrite(&f, body, (u32)bodyLen) != (u32)bodyLen)
                break;

            done += expected;
            chunk++;
            wrote = True;
            if (progress) progress(done, item->size);
        }

        if (!wrote) break;
    }

    FileClose(&f);

    if (done != item->size)
    {
        FileDelete(dest_path);
        return False;
    }

    if (progress) progress(item->size, item->size);
    return True;
}
