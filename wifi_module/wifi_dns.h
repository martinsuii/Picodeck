// PicoDeck WiFi module: captive-portal DNS responder.
//
// While the hotspot (wifi_ap.c) is up, answers every A query with the AP
// address (192.168.4.1). Combined with the port-80 redirect this makes phones
// and PCs open the hotspot status page automatically after joining.
#ifndef WIFI_DNS_H
#define WIFI_DNS_H

void wifi_dns_start(void);
void wifi_dns_stop(void);

#endif
