// ****************************************************************************
//
//                  PicoDeck — RAM log ring with SD flush
//
// ****************************************************************************

#ifndef _LOG_H
#define _LOG_H

#include "../include.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LOG_RING_SIZE 4096u
#define LOG_PATH      "/log.log"

void LogInit(void);
void LogEvent(const char* tag, const char* msg);
void LogClear(void);
Bool LogFlush(void);
Bool LogDeleteFile(void);

u32 LogUsed(void);
u32 LogPending(void);

#ifdef __cplusplus
}
#endif

#endif // _LOG_H
