// ****************************************************************************
//
//              PicoDeck — native WiFi module (core 1)
//
//   Detects the WiFi module image in the game flash region and starts it on
//   core 1. The module speaks the Companion Link protocol on TCP 2323 using
//   the Pico W's own radio.
//
//   The module is not a game: it exports a small header with its entry point
//   and a fixed shared RAM page (see wifi_module/wifi_shared.h).
//
// ****************************************************************************

#include "../include.h"
#include "native_wifi.h"
#include "../../wifi_module/wifi_shared.h"

static const wifi_hdr_t* g_hdr = NULL;
static wifi_shared_t*    g_sh  = NULL;
static Bool g_started = False;
static char g_ip[16];
static int g_bat_mv = -1;

static inline void mem_barrier(void)
{
    __asm volatile("dmb" ::: "memory");
}

// ---------------------------------------------------------------------------
// detection
// ---------------------------------------------------------------------------

static const wifi_hdr_t* FindModule(void)
{
    const u32 base = 0x10000100u;
    // The module image is ~300 KB; its header sits wherever the linker put
    // .rodata, sometimes past 64 KB. Scan the whole game area below the app
    // slot, not just the first 64 KB.
    for (u32 off = 0; off + sizeof(wifi_hdr_t) <= 0x50000u; off += 4)
    {
        const u32* p = (const u32*)(base + off);
        if (p[0] != WIFI_HDR_MAGIC) continue;
        const wifi_hdr_t* h = (const wifi_hdr_t*)p;
        u32 entry = h->entry & ~1u;
        if (h->version != WIFI_PROTO_VERSION) continue;
        if (entry < base || entry >= 0x100E0000u) continue;
        if (h->shared != WIFI_SHARED_ADDR) continue;
        return h;
    }
    return NULL;
}

Bool NativeWifiPresent(void)
{
    if (!g_hdr) g_hdr = FindModule();
    return g_hdr != NULL;
}

static Bool g_failed = False;
static Bool g_skipped = False;

Bool NativeWifiStart(void)
{
    if (g_started) return True;
    if (g_failed) return False;
    if (!NativeWifiPresent()) return False;

    g_sh = (wifi_shared_t*)WIFI_SHARED_ADDR;
    g_sh->stage = 0;
    mem_barrier();

    // Safe mode: put /no_wifi on the SD card. (No key-based safe mode: a
    // stuck button would otherwise silently disable WiFi on every boot.)
    if (DiskValid()) {
        sFile f;
        FileInit(&f);
        if (FileOpen(&f, "/no_wifi") || FileOpen(&f, "/NO_WIFI")) {
            FileClose(&f);
            g_skipped = True;
            return False;
        }
    }

    // Initialise the shared page so a stale module from a previous boot
    // cannot confuse us.
    g_sh->ready = 0;
    g_sh->stopped = 0;
    g_sh->paused = 0;
    g_sh->pause_req = 0;
    g_sh->shutdown_req = 0;
    g_sh->battery_mv = 0;
    g_sh->cmd_head = g_sh->cmd_tail = 0;
    g_sh->rep_head = g_sh->rep_tail = 0;
    g_sh->http_state = 0;
    g_sh->http_len = 0;
    g_sh->http_code = 0;
    g_sh->http_err = 0;
    g_sh->net_features = 0;
    g_sh->ap_state = 0;
    g_sh->ap_up = 0;
    g_sh->ap_clients = 0;
    g_sh->ap_ip[0] = 0;
    g_sh->ap_ssid[0] = 0;
    g_sh->cred_seq = 0;
    g_sh->cred_ack = 0;
    g_sh->cred_ssid[0] = 0;
    g_sh->cred_pass[0] = 0;
    for (int i = 0; i < WIFI_NET_SOCKETS; i++)
    {
        g_sh->net_state[i] = 0;
        g_sh->net_err[i] = 0;
        g_sh->net_rx_len[i] = 0;
        g_sh->net_tx_len[i] = 0;
        g_sh->net_events[i] = 0;
    }
    mem_barrier();

    // GP29 is the radio's SPI clock once the module runs; sample the battery
    // now and serve the cached value from then on.
    g_bat_mv = GetBatInt();

    Core1Exec((pCore1Fnc)(uintptr_t)g_hdr->entry);

    // The radio firmware download takes a moment.
    for (int i = 0; i < 500; i++)
    {
        if (g_sh->ready) break;
        WaitMs(10);
    }

    if (!g_sh->ready) {
        // Five seconds is well past radio firmware load. Stop core 1 and
        // leave the stage value for the status screen.
        Core1Reset();
        g_started = False;
        g_failed = True;
        return False;
    }

    g_started = True;
    return True;
}

Bool NativeWifiFailed(void)
{
    return g_failed && !g_skipped;
}

u32 NativeWifiFailStage(void)
{
    return g_sh ? (u32)g_sh->stage : 0;
}

Bool NativeWifiReady(void)
{
    return g_started && g_sh && g_sh->ready;
}

Bool NativeWifiLinkUp(void)
{
    return NativeWifiReady() && (g_sh->link_up || g_sh->ap_up);
}

int NativeWifiRssi(void)
{
    return NativeWifiReady() ? (int)g_sh->rssi : 0;
}

int NativeWifiClients(void)
{
    if (!NativeWifiReady()) return 0;
    int n = (int)g_sh->clients;
    int ap = (int)g_sh->ap_clients;
    return n > ap ? n : ap;
}

const char* NativeWifiIp(void)
{
    g_ip[0] = 0;
    if (!NativeWifiReady()) return g_ip;

    // Copy under the seqlock so the UI never sees a half-written string.
    for (int tries = 0; tries < 4; tries++)
    {
        u32 s1 = g_sh->seq;
        if (s1 & 1u) continue;
        mem_barrier();
        int i = 0;
        for (; i < (int)sizeof(g_ip) - 1; i++)
        {
            char c = (char)g_sh->ip[i];
            g_ip[i] = c;
            if (!c) break;
        }
        g_ip[sizeof(g_ip) - 1] = 0;
        mem_barrier();
        if (g_sh->seq == s1) break;
    }
    return g_ip;
}

// ---------------------------------------------------------------------------
// hotspot
// ---------------------------------------------------------------------------

Bool NativeWifiHotspotUp(void)
{
    return NativeWifiReady() && g_sh->ap_up;
}

const char* NativeWifiHotspotIp(void)
{
    static char ip[16];
    ip[0] = 0;
    if (!NativeWifiReady()) return ip;
    for (int i = 0; i < (int)sizeof(ip) - 1; i++)
    {
        ip[i] = (char)g_sh->ap_ip[i];
        if (!ip[i]) break;
    }
    ip[sizeof(ip) - 1] = 0;
    return ip;
}

Bool NativeWifiHotspotStart(const char* ssid, const char* pass)
{
    if (!NativeWifiReady() || !ssid || !ssid[0]) return False;
    if (StrLen(ssid) > 32) return False;
    if (pass && pass[0] && (StrLen(pass) < 8 || StrLen(pass) > 63)) return False;

    char line[WIFI_LINE_MAX];
    strcpy(line, "HOTSPOT START ");
    int at = (int)StrLen(line);
    for (int i = 0; ssid[i] && at < WIFI_LINE_MAX - 2; i++) line[at++] = ssid[i];
    line[at++] = '|';
    if (pass)
        for (int i = 0; pass[i] && at < WIFI_LINE_MAX - 1; i++) line[at++] = pass[i];
    line[at] = 0;
    NativeWifiSend(line);
    return True;
}

void NativeWifiHotspotStop(void)
{
    if (NativeWifiReady()) NativeWifiSend("HOTSPOT STOP");
}

// ---------------------------------------------------------------------------
// line queue
// ---------------------------------------------------------------------------

void NativeWifiSend(const char* line)
{
    if (!NativeWifiReady() || !line) return;

    u32 head = g_sh->cmd_head;
    u32 tail = g_sh->cmd_tail;
    if (head - tail >= WIFI_CMD_SLOTS) return;

    char* slot = g_sh->cmd[head & (WIFI_CMD_SLOTS - 1)];
    int n = 0;
    while (line[n] && n < WIFI_LINE_MAX - 1) { slot[n] = line[n]; n++; }
    slot[n] = 0;
    mem_barrier();
    g_sh->cmd_head = head + 1;
}

// Queue a line and wait for ring space. Used for multi-line listings and
// downloads, where dropping a line would corrupt the protocol stream.
Bool NativeWifiSendWait(const char* line, u32 timeout_ms)
{
    if (!NativeWifiReady() || !line) return False;
    u32 start = Millis();
    for (;;)
    {
        u32 head = g_sh->cmd_head;
        u32 tail = g_sh->cmd_tail;
        if (head - tail < WIFI_CMD_SLOTS) break;
        if ((u32)(Millis() - start) >= timeout_ms) return False;
        WaitMs(1);
    }

    u32 head = g_sh->cmd_head;
    char* slot = g_sh->cmd[head & (WIFI_CMD_SLOTS - 1)];
    int n = 0;
    while (line[n] && n < WIFI_LINE_MAX - 1) { slot[n] = line[n]; n++; }
    slot[n] = 0;
    mem_barrier();
    g_sh->cmd_head = head + 1;
    return True;
}

Bool NativeWifiPopReply(char* out, int max)
{
    if (!NativeWifiReady() || !out || max <= 0) return False;

    u32 head = g_sh->rep_head;
    u32 tail = g_sh->rep_tail;
    if (head == tail) return False;

    const char* slot = g_sh->rep[tail & (WIFI_REP_SLOTS - 1)];
    int i = 0;
    while (slot[i] && i < max - 1) { out[i] = slot[i]; i++; }
    out[i] = 0;
    mem_barrier();
    g_sh->rep_tail = tail + 1;
    return True;
}

// ---------------------------------------------------------------------------
// flash safety
// ---------------------------------------------------------------------------

Bool NativeWifiPause(void)
{
    if (!g_started) return True;
    if (!NativeWifiReady()) { NativeWifiShutdown(); return True; }

    g_sh->pause_req = 1;
    mem_barrier();

    for (int i = 0; i < 2000; i++)
    {
        if (g_sh->paused) return True;
        WaitMs(1);
    }

    // Could not park: reset core 1 so a flash erase cannot fault it.
    g_sh->pause_req = 0;
    mem_barrier();
    NativeWifiShutdown();
    return True;
}

void NativeWifiResume(void)
{
    if (!g_started || !g_sh) return;
    g_sh->pause_req = 0;
    mem_barrier();
}

void NativeWifiShutdown(void)
{
    if (!g_started || !g_sh) return;

    // Wake a parked module so it can see the shutdown request.
    g_sh->pause_req = 0;
    mem_barrier();
    g_sh->shutdown_req = 1;
    mem_barrier();
    for (int i = 0; i < 300; i++)
    {
        if (g_sh->stopped) break;
        WaitMs(10);
    }

    Core1Reset();
    g_started = False;
}

// ---------------------------------------------------------------------------
// HTTP GET (used by the app store)
// ---------------------------------------------------------------------------

const char* NativeWifiHttpGet(const char* url, int* outLen)
{
    if (outLen) *outLen = 0;
    if (!NativeWifiReady() || !NativeWifiLinkUp() || !url) return NULL;
    if (StrLen(url) + 10 >= WIFI_LINE_MAX) return NULL;

    char line[WIFI_LINE_MAX];
    strcpy(line, "HTTP GET ");
    strcat(line, url);

    // If a previous request timed out, cancel it before queueing the retry.
    // The module also does this defensively, but this keeps the shared state
    // clean even if the command queue was full during the timeout.
    if (g_sh->http_state == 1)
    {
        NativeWifiSend("HTTP ABORT");
        WaitMs(30);
    }

    g_sh->http_len = 0;
    g_sh->http_err = 0;
    g_sh->http_code = 0;
    mem_barrier();
    g_sh->http_state = 0;

    NativeWifiSend(line);

    u32 start = Millis();
    while ((u32)(Millis() - start) < 15000)
    {
        if (g_sh->http_state == 2)
        {
            if (outLen) *outLen = (int)g_sh->http_len;
            return (const char*)WIFI_HTTP_BUF_ADDR;
        }
        if (g_sh->http_state == 3) return NULL;
        WaitMs(20);
    }

    // Do not leave an active lwIP connection behind: the caller retries.
    NativeWifiSend("HTTP ABORT");
    return NULL;
}

// ---------------------------------------------------------------------------
// /wifi.cnf credentials
// ---------------------------------------------------------------------------

void WifiSaveCreds(const char* ssid, const char* pass)
{
    DiskAutoMount();
    sFile f;
    FileInit(&f);
    if (!FileCreate(&f, "/wifi.cnf")) return;
    FileWrite(&f, ssid, (u32)StrLen(ssid));
    FileWrite(&f, "\n", 1);
    FileWrite(&f, pass, (u32)StrLen(pass));
    FileWrite(&f, "\n", 1);
    FileClose(&f);

    u8 a = GetFileAttr("/wifi.cnf");
    SetFileAttr("/wifi.cnf", (u8)(a | ATTR_HID));
}

Bool WifiLoadCreds(char* ssid, int ssidlen, char* pass, int passlen)
{
    DiskAutoMount();
    sFile f;
    FileInit(&f);
    if (!FileOpen(&f, "/wifi.cnf")) return False;

    char buf[160];
    u32 n = FileRead(&f, buf, sizeof(buf) - 1);
    FileClose(&f);
    buf[n] = 0;

    int i = 0, k = 0;
    while (i < (int)n && buf[i] != '\n' && buf[i] != '\r')
    { if (k < ssidlen - 1) ssid[k++] = buf[i]; i++; }
    ssid[k] = 0;
    while (i < (int)n && (buf[i] == '\n' || buf[i] == '\r')) i++;
    k = 0;
    while (i < (int)n && buf[i] != '\n' && buf[i] != '\r')
    { if (k < passlen - 1) pass[k++] = buf[i]; i++; }
    pass[k] = 0;

    return ssid[0] != 0;
}

// ---------------------------------------------------------------------------
// multi-network credential store (/wifi_networks.cnf)
// ---------------------------------------------------------------------------

#define WIFI_STORE_PATH "/wifi_networks.cnf"
#define WIFI_STORE_TMP  "/wifi_networks.tmp"
#define WIFI_STORE_MAX_BYTES 2048

static Bool g_store_checked = False;

static void WifiTrimEol(char* s)
{
    int n = (int)StrLen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
}

static int WifiParseStore(const char* buf, WifiSavedNet* out, int max)
{
    int count = 0;
    char ssid[33];
    char pass[65];
    Bool have_ssid = False;
    ssid[0] = 0;
    pass[0] = 0;

    const char* p = buf;
    while (*p && count < max)
    {
        const char* eol = p;
        while (*eol && *eol != '\n' && *eol != '\r') eol++;
        char line[128];
        int len = (int)(eol - p);
        if (len > (int)sizeof(line) - 1) len = (int)sizeof(line) - 1;
        memcpy(line, p, (u32)len);
        line[len] = 0;
        WifiTrimEol(line);

        if (line[0] && line[0] != '#' && line[0] != ';')
        {
            if (strncmp(line, "ssid=", 5) == 0)
            {
                strncpy(ssid, line + 5, sizeof(ssid) - 1);
                ssid[sizeof(ssid) - 1] = 0;
                pass[0] = 0;
                have_ssid = True;
            }
            else if (strncmp(line, "pass=", 5) == 0 && have_ssid)
            {
                strncpy(pass, line + 5, sizeof(pass) - 1);
                pass[sizeof(pass) - 1] = 0;
                strncpy(out[count].ssid, ssid, sizeof(out[count].ssid) - 1);
                out[count].ssid[sizeof(out[count].ssid) - 1] = 0;
                strncpy(out[count].pass, pass, sizeof(out[count].pass) - 1);
                out[count].pass[sizeof(out[count].pass) - 1] = 0;
                count++;
                have_ssid = False;
            }
        }

        p = eol;
        while (*p == '\r' || *p == '\n') p++;
    }

    // An open network may end at "ssid=" with no pass line at all.
    if (have_ssid && count < max)
    {
        strncpy(out[count].ssid, ssid, sizeof(out[count].ssid) - 1);
        out[count].ssid[sizeof(out[count].ssid) - 1] = 0;
        out[count].pass[0] = 0;
        count++;
    }
    return count;
}

static void WifiStoreBody(sFile* f, const WifiSavedNet* nets, int count)
{
    const char* hdr = "# PicoDeck WiFi networks v1\n";
    FileWrite(f, hdr, (u32)StrLen(hdr));
    for (int i = 0; i < count; i++)
    {
        FileWrite(f, "ssid=", 5);
        FileWrite(f, nets[i].ssid, (u32)StrLen(nets[i].ssid));
        FileWrite(f, "\npass=", 6);
        FileWrite(f, nets[i].pass, (u32)StrLen(nets[i].pass));
        FileWrite(f, "\n", 1);
    }
}

static Bool WifiStoreWrite(const WifiSavedNet* nets, int count)
{
    DiskAutoMount();

    sFile f;
    FileInit(&f);
    FileDelete(WIFI_STORE_TMP);
    if (FileCreate(&f, WIFI_STORE_TMP))
    {
        WifiStoreBody(&f, nets, count);
        FileClose(&f);
        FileDelete(WIFI_STORE_PATH);
        if (!FileMove(WIFI_STORE_TMP, WIFI_STORE_PATH))
        {
            // FileMove can fail on some FAT paths; write the final file direct.
            FileInit(&f);
            if (FileCreate(&f, WIFI_STORE_PATH))
            {
                WifiStoreBody(&f, nets, count);
                FileClose(&f);
            }
            FileDelete(WIFI_STORE_TMP);
        }
    }
    else
    {
        // Last resort: overwrite in place.
        FileInit(&f);
        if (!FileCreate(&f, WIFI_STORE_PATH)) return False;
        WifiStoreBody(&f, nets, count);
        FileClose(&f);
    }

    u8 a = GetFileAttr(WIFI_STORE_PATH);
    SetFileAttr(WIFI_STORE_PATH, (u8)(a | ATTR_HID));

    // Keep the two-line file the ESP32 bridge understands.
    if (count > 0)
        WifiSaveCreds(nets[0].ssid, nets[0].pass);
    else
        FileDelete("/wifi.cnf");

    return True;
}

static void WifiImportLegacy(WifiSavedNet* nets, int* count, int max)
{
    char ssid[33];
    char pass[65];
    ssid[0] = 0;
    pass[0] = 0;

    if (WifiLoadCreds(ssid, sizeof(ssid), pass, sizeof(pass)) && ssid[0])
    {
        strncpy(nets[*count].ssid, ssid, sizeof(nets[*count].ssid) - 1);
        nets[*count].ssid[sizeof(nets[*count].ssid) - 1] = 0;
        strncpy(nets[*count].pass, pass, sizeof(nets[*count].pass) - 1);
        nets[*count].pass[sizeof(nets[*count].pass) - 1] = 0;
        (*count)++;
    }

    // /wifi.cfg (ssid= / pass=) is the older native seed file.
    sFile f;
    FileInit(&f);
    if ((*count < max) && (FileOpen(&f, "/wifi.cfg") || FileOpen(&f, "/WIFI.CFG")))
    {
        char buf[256];
        u32 n = FileRead(&f, buf, sizeof(buf) - 1);
        FileClose(&f);
        buf[n] = 0;
        ssid[0] = 0;
        pass[0] = 0;
        char* p = buf;
        while (*p)
        {
            char* eol = p;
            while (*eol && *eol != '\n' && *eol != '\r') eol++;
            char save = *eol;
            *eol = 0;
            if (strncmp(p, "ssid=", 5) == 0)
            {
                strncpy(ssid, p + 5, sizeof(ssid) - 1);
                ssid[sizeof(ssid) - 1] = 0;
            }
            else if (strncmp(p, "pass=", 5) == 0)
            {
                strncpy(pass, p + 5, sizeof(pass) - 1);
                pass[sizeof(pass) - 1] = 0;
            }
            *eol = save;
            p = eol;
            while (*p == '\r' || *p == '\n') p++;
        }
        if (ssid[0])
        {
            Bool dup = False;
            for (int i = 0; i < *count; i++)
                if (!strcmp(nets[i].ssid, ssid)) dup = True;
            if (!dup)
            {
                strncpy(nets[*count].ssid, ssid, sizeof(nets[*count].ssid) - 1);
                nets[*count].ssid[sizeof(nets[*count].ssid) - 1] = 0;
                strncpy(nets[*count].pass, pass, sizeof(nets[*count].pass) - 1);
                nets[*count].pass[sizeof(nets[*count].pass) - 1] = 0;
                (*count)++;
            }
        }
    }
}

static void WifiEnsureStore(void)
{
    if (g_store_checked) return;
    DiskAutoMount();
    if (!DiskValid()) return;      // retry once a card is inserted
    g_store_checked = True;
    if (FileExist(WIFI_STORE_PATH)) return;

    WifiSavedNet nets[WIFI_MAX_SAVED];
    int count = 0;
    WifiImportLegacy(nets, &count, WIFI_MAX_SAVED);
    if (count > 0) WifiStoreWrite(nets, count);
}

int WifiLoadNetworks(WifiSavedNet* out, int max)
{
    if (!out || max <= 0) return 0;
    WifiEnsureStore();
    DiskAutoMount();
    if (!DiskValid()) return 0;

    static char buf[WIFI_STORE_MAX_BYTES];
    sFile f;
    FileInit(&f);
    if (!FileOpen(&f, WIFI_STORE_PATH)) return 0;
    u32 n = FileRead(&f, buf, sizeof(buf) - 1);
    FileClose(&f);
    buf[n] = 0;
    return WifiParseStore(buf, out, max);
}

Bool WifiRememberNetwork(const char* ssid, const char* pass)
{
    if (!ssid || !ssid[0] || StrLen(ssid) > 32) return False;
    if (pass && StrLen(pass) > 64) return False;

    WifiSavedNet nets[WIFI_MAX_SAVED];
    int count = WifiLoadNetworks(nets, WIFI_MAX_SAVED);

    // Remove an older copy of this SSID, then insert at the front.
    int w = 0;
    for (int i = 0; i < count; i++)
    {
        if (!strcmp(nets[i].ssid, ssid)) continue;
        if (w != i) nets[w] = nets[i];
        w++;
    }
    count = w;
    if (count >= WIFI_MAX_SAVED) count = WIFI_MAX_SAVED - 1;
    for (int i = count; i > 0; i--) nets[i] = nets[i - 1];
    strncpy(nets[0].ssid, ssid, sizeof(nets[0].ssid) - 1);
    nets[0].ssid[sizeof(nets[0].ssid) - 1] = 0;
    strncpy(nets[0].pass, pass ? pass : "", sizeof(nets[0].pass) - 1);
    nets[0].pass[sizeof(nets[0].pass) - 1] = 0;
    count++;

    return WifiStoreWrite(nets, count);
}

void WifiCredentialPoll(void)
{
    if (!NativeWifiReady() || NativeWifiHotspotUp()) return;
    if (g_sh->cred_seq == g_sh->cred_ack) return;

    char ssid[33];
    char pass[65];
    for (int i = 0; i < (int)sizeof(ssid) - 1; i++)
    {
        ssid[i] = (char)g_sh->cred_ssid[i];
        if (!ssid[i]) break;
    }
    ssid[sizeof(ssid) - 1] = 0;
    for (int i = 0; i < (int)sizeof(pass) - 1; i++)
    {
        pass[i] = (char)g_sh->cred_pass[i];
        if (!pass[i]) break;
    }
    pass[sizeof(pass) - 1] = 0;

    if (ssid[0] && !WifiRememberNetwork(ssid, pass)) return;   // retry on next poll
    mem_barrier();
    g_sh->cred_ack = g_sh->cred_seq;
}

// ---------------------------------------------------------------------------
// saved-network connect
// ---------------------------------------------------------------------------

static void SendConnect(const char* ssid, const char* pass);

static int g_connect_index;

void NativeWifiAutoConnectRestart(void)
{
    if (!NativeWifiReady() || NativeWifiHotspotUp()) return;

    WifiSavedNet nets[WIFI_MAX_SAVED];
    int count = WifiLoadNetworks(nets, WIFI_MAX_SAVED);
    if (count <= 0) return;
    if (g_connect_index >= count) g_connect_index = 0;
    SendConnect(nets[g_connect_index].ssid, nets[g_connect_index].pass);
    g_connect_index++;
}

void NativeWifiAutoConnectPoll(void)
{
    if (NativeWifiReady()) WifiCredentialPoll();
}

// ---------------------------------------------------------------------------
// SD seed (/wifi.cfg)
// ---------------------------------------------------------------------------

int LauncherBatMv(void)
{
    if (g_bat_mv >= 0 && NativeWifiReady()) return g_bat_mv;
    return GetBatInt();
}

void NativeWifiPublishBattery(void)
{
    if (!NativeWifiReady()) return;
    if (g_bat_mv < 0) g_bat_mv = GetBatInt();
    g_sh->battery_mv = g_bat_mv;
}

int NativeWifiScan(NativeWifiNet* out, int max, u32 timeout_ms)
{
    if (!NativeWifiReady() || !out || max <= 0) return -1;

    u32 gen = g_sh->scan_gen;
    NativeWifiSend("WIFI SCAN");

    u32 start = Millis();
    while ((u32)(Millis() - start) < timeout_ms)
    {
        if (g_sh->scan_gen != gen)
        {
            int n = (int)g_sh->scan_count;
            if (n > 16) n = 16;
            if (n > max) n = max;
            for (int i = 0; i < n; i++)
            {
                strncpy(out[i].ssid, (const char*)g_sh->scan_ssid[i], sizeof(out[i].ssid) - 1);
                out[i].ssid[sizeof(out[i].ssid) - 1] = 0;
                out[i].rssi = (int)g_sh->scan_rssi[i];
            }
            return n;
        }
        WaitMs(20);
    }
    return -2;
}

static void SendConnect(const char* ssid, const char* pass)
{
    char line[WIFI_LINE_MAX];
    strcpy(line, "WIFI CONNECT ");
    int at = (int)strlen(line);
    for (int i = 0; ssid[i] && at < WIFI_LINE_MAX - 2; i++) line[at++] = ssid[i];
    line[at++] = '|';
    for (int i = 0; pass[i] && at < WIFI_LINE_MAX - 1; i++) line[at++] = pass[i];
    line[at] = 0;
    NativeWifiSend(line);
}

void NativeWifiSeedFromSd(void)
{
    if (!NativeWifiReady() || !DiskValid()) return;
    WifiEnsureStore();
    NativeWifiAutoConnectRestart();
}
