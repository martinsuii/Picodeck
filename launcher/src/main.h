// ****************************************************************************
//
//                  PicoDeck — main header
//
// ****************************************************************************

#ifndef _MAIN_H
#define _MAIN_H

// Launcher version — bump on every change (major.minor.patch).
#define LAUNCHER_VERSION_MAJOR  1
#define LAUNCHER_VERSION_MINOR  0
#define LAUNCHER_VERSION_PATCH  6
#define LAUNCHER_VERSION_STR    "1.0.6"

// PicoLibSDK's Time() returns microseconds (timer_hw->timerawl). Use Millis()
// for anything that expects milliseconds.
static inline u32 Millis(void) { return Time() / 1000u; }

static inline int StrNComp(const char* a, const char* b, int n)
{
    while (n > 0)
    {
        u8 ca = (u8)*a++, cb = (u8)*b++;
        if (ca != cb) return (int)ca - (int)cb;
        if (!ca) return 0;
        n--;
    }
    return 0;
}

static inline void StrCopyN(char* d, const char* s, int n)
{
    while (n > 0 && *s) { *d++ = *s++; n--; }
    while (n-- > 0) *d++ = 0;
}

#endif // _MAIN_H
