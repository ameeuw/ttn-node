#ifndef WEB_H_
#define WEB_H_

#include "include.h"

// HTTP server (port 80): web UI from LittleFS (gzip) and the REST API under /api.
// Authentication (web.cpp): the UI files are public, /api is protected. Without an admin
// password (setup mode) the API only answers clients on the access point (403 {setup: true}
// otherwise). With one: session cookie from /api/login, or HTTP Basic per request; 401 otherwise.
//
//   GET  /api/session                     {authEnabled, authenticated, access, setup, apSsid}  (public)
//   POST /api/login         {user, password}  -> session cookie (public)
//   POST /api/logout                      (public)
//   GET  /api/status                      {time, uptimeMs, lora, system, tasks, registry}
//   GET  /api/status/lora|gps|power|payloads|system|tasks|registry   {time, uptimeMs, <section>}  (gps: null without GPS)
//   GET  /api/lora/uplinks|downlinks      {time, uptimeMs, items: [{fPort, bytes[], uptimeMs, time}]}
//   POST /api/lora/uplink   {fPort, hex}  queue an uplink
//   POST /api/lora/rejoin                 forget the session, join again
//   GET  /api/payloads                    {payloads[], defaults, limits, sources}
//   POST /api/payloads      {payloads[]}  replace all payload definitions (payloads.h)
//   POST /api/payloads/defaults           back to the compiled-in definitions
//   POST /api/payloads/test {payload, input?, send?}  encode -> {input, values, bytes[], size}
//   GET  /api/config                      settings without secrets (no password, no hash)
//   POST /api/config        {wifi|lora|mqtt|auth: {...}}  partial update (new password: new session cookie)
//   POST /api/time          {time}        set the clock (UTC seconds)
//   POST /api/reboot
// time = UTC seconds or null (clock not set), uptimeMs = millis(). Errors: {ok:false, error}.
void initWeb();
// Call from loop(): DNS for the captive portal, deferred reboot.
void webLoop();
// Log out all browser sessions (called after the user or password changed).
void applyAuthConfig();

#endif
