// ****************************************************************************
//
//                  PicoDeck — credential manager visibility toggle
//
//   Enabled from the calculator with the code 789789. Writes
//   /Conf/credman.txt; while it exists SETTINGS shows Credential manager.
//   //
// ****************************************************************************

#ifndef _CRED_MODE_H
#define _CRED_MODE_H

#include "../include.h"

#ifdef __cplusplus
extern "C" {
#endif

// True when the marker file exists on the SD card.
Bool CredModeEnabled(void);

// Toggle Credential manager visibility. Returns False if SD is unavailable.
Bool CredModeToggle(Bool* enabled);

#ifdef __cplusplus
}
#endif

#endif // _CRED_MODE_H
