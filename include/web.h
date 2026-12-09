#ifndef WEB_H_
#define WEB_H_

#include "include.h"

// HTTP server: static web UI from LittleFS (gzip), status/config REST API, captive portal.
void initWeb();
// Call from loop(): DNS for the captive portal, deferred reboot.
void webLoop();

#endif
