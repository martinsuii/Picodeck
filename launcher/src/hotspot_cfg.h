// ****************************************************************************
//
//                  PicoDeck — hotspot configuration (/Conf/hotspot.cnf)
//
// ****************************************************************************

#ifndef _HOTSPOT_CFG_H
#define _HOTSPOT_CFG_H

#include "../include.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOTSPOT_CFG_PATH   "/Conf/hotspot.cnf"
#define HOTSPOT_DEFAULT_SSID "PicoPad"
#define HOTSPOT_DEFAULT_PASS "picodeck"
#define HOTSPOT_DEFAULT_CHANNEL 3

typedef struct {
    char ssid[33];
    char pass[64];
    u8   channel;
} HotspotCfg;

void HotspotCfgDefaults(HotspotCfg* c);
Bool HotspotCfgValid(const HotspotCfg* c);
Bool HotspotCfgLoad(HotspotCfg* c);
Bool HotspotCfgSave(const HotspotCfg* c);

#ifdef __cplusplus
}
#endif

#endif // _HOTSPOT_CFG_H
