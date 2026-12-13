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

// Background companion host: USB CDC is always on; the hotspot is optional.

#ifdef __cplusplus
}
#endif

#endif // _COMPANION_H
