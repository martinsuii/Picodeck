// ****************************************************************************
//
//                  PicoDeck — hidden developer screens
//
// ****************************************************************************

#ifndef _DEVTOOLS_H
#define _DEVTOOLS_H

#include "../include.h"

#ifdef __cplusplus
extern "C" {
#endif

// Run the hidden screen for a calculator entry code. Returns True if matched.
Bool DevCodeRun(const char* code);

#ifdef __cplusplus
}
#endif

#endif // _DEVTOOLS_H
