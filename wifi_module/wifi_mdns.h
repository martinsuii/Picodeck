// Minimal mDNS responder: picopad.local -> current STA/AP address.
#ifndef WIFI_MDNS_H
#define WIFI_MDNS_H

void wifi_mdns_start(void);
void wifi_mdns_stop(void);
void wifi_mdns_poll(void);

#endif
