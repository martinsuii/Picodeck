// ****************************************************************************
//              PicoDeck — HTTPS proxy config (/Conf/PROXY.CFG)
// ****************************************************************************
#ifndef _PROXY_H
#define _PROXY_H

#include "../include.h"

#ifdef __cplusplus
extern "C" {
#endif

// Load /Conf/PROXY.CFG into RAM (clears active state on failure).
Bool        ProxyLoad(void);
Bool        ProxyActive(void);
const char* ProxyHost(void);
int         ProxyPort(void);
const char* ProxyToken(void);
void        ProxyApplyToModule(void);
Bool        ProxyPing(void);   // configured proxy answers /ping


// True when /PROXY.PXY exists on the SD card root.
Bool        ProxyRootPresent(void);

// Install /PROXY.PXY -> /Conf/PROXY.CFG (validate, ping, verify, delete root).
// Returns NULL on success, or a short error message.
const char* ProxyInstallFromRoot(void);
void        ProxyRemove(void);

#ifdef __cplusplus
}
#endif

#endif // _PROXY_H
