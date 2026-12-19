// ****************************************************************************
//
//                  PicoDeck — Companion Link
//
// ****************************************************************************

#ifndef _COMPANION_H
#define _COMPANION_H

#include "../include.h"

#ifdef __cplusplus
extern "C" {
#endif

// Always-on USB CDC service: init at boot and poll from the menu loop, so the
// desktop/Android companion works without opening a special screen.
void CompanionUsbInit(void);
void CompanionPoll(void);
void CompanionServicePoll(void);

// Run one safe read-only companion command and capture its reply lines.
// Returns output length, or -1 when blocked/not available.
int CompanionConsoleExec(const char* line, char* out, int max);

// Background companion host: USB CDC is always on; the hotspot is optional.

#ifdef __cplusplus
}
#endif

#endif // _COMPANION_H
