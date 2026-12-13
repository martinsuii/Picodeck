// PicoDeck WiFi module: small HTTP + WebSocket server (port 80).
#ifndef WIFI_WEB_H
#define WIFI_WEB_H

#include <stdbool.h>

void wifi_web_start(void);
void wifi_web_stop(void);
void wifi_web_poll(void);

bool wifi_web_active(void);
int  wifi_web_clients(void);   // WebSocket clients

#endif
