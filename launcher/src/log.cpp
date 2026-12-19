// ****************************************************************************
//
//                  PicoDeck — RAM log ring with SD flush
//
// ****************************************************************************

#include "../include.h"
#include "log.h"
#include "settings.h"

static char g_log_ring[LOG_RING_SIZE];
static u32  g_log_seq;
static u32  g_log_len;
static u32  g_log_flushed;

static u32 LogOldest(void)
{
    return g_log_seq > g_log_len ? g_log_seq - g_log_len : 0;
}

static void LogPutChar(char c)
{
    g_log_ring[g_log_seq % LOG_RING_SIZE] = c;
    g_log_seq++;
    if (g_log_len < LOG_RING_SIZE) g_log_len++;
    u32 old = LogOldest();
    if (g_log_flushed < old) g_log_flushed = old;
}

static void LogPutStr(const char* s)
{
    while (*s) LogPutChar(*s++);
}

void LogEvent(const char* tag, const char* msg)
{
    if (!SettingsLogEnabled()) return;
    if (!tag) tag = "LOG";
    if (!msg) msg = "";

    char tmp[12];
    LogPutChar('[');
    DecNum(tmp, Millis(), 0);
    LogPutStr(tmp);
    LogPutStr("] ");
    LogPutStr(tag);
    LogPutStr(": ");
    int n = 0;
    while (msg[n] && n < 110) { LogPutChar(msg[n]); n++; }
    LogPutChar('\r');
    LogPutChar('\n');
}

void LogClear(void)
{
    g_log_seq = 0;
    g_log_len = 0;
    g_log_flushed = 0;
}

Bool LogDeleteFile(void)
{
    if (!DiskValid()) return False;
    if (!FileExist(LOG_PATH)) return True;
    return FileDelete(LOG_PATH);
}

Bool LogFlush(void)
{
    if (g_log_seq == g_log_flushed) return True;
    if (!DiskValid()) return False;

    u32 start = g_log_flushed;
    u32 oldest = LogOldest();
    if (start < oldest) start = oldest;

    sFile f;
    FileInit(&f);
    if (FileExist(LOG_PATH))
    {
        if (!FileOpen(&f, LOG_PATH)) return False;
        if (!FileSeekEnd(&f)) { FileClose(&f); return False; }
    }
    else
    {
        if (!FileCreate(&f, LOG_PATH)) return False;
    }

    while (start < g_log_seq)
    {
        u32 off = start % LOG_RING_SIZE;
        u32 chunk = g_log_seq - start;
        if (chunk > LOG_RING_SIZE - off) chunk = LOG_RING_SIZE - off;
        u32 n = FileWrite(&f, &g_log_ring[off], chunk);
        if (n != chunk) break;
        start += chunk;
        g_log_flushed = start;
    }
    FileClose(&f);
    return start == g_log_seq;
}

u32 LogUsed(void) { return g_log_len; }

u32 LogPending(void)
{
    u32 oldest = LogOldest();
    u32 start = g_log_flushed < oldest ? oldest : g_log_flushed;
    return g_log_seq > start ? g_log_seq - start : 0;
}

void LogInit(void)
{
    LogClear();
    if (SettingsLogEnabled()) LogEvent("BOOT", LAUNCHER_VERSION_STR);
}
