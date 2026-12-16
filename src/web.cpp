#include "web.h"
#include "auth-hash.h"
#include "config.h"
#include "status.h"
#include "json-checked.h"
#include "reboot-plan.h"
#include <AsyncJson.h>
#include <esp_random.h>
#include <mbedtls/base64.h>

static AsyncWebServer server(80);
static DNSServer dnsServer;
static uint32_t rebootAtMs = 0; // 0 = no reboot scheduled

// Out of heap: a constant answer that needs no JSON document and no String.
static void sendNoMemory(AsyncWebServerRequest *request)
{
    request->send(503, "application/json", "{\"ok\":false,\"error\":\"not enough free memory, try again\"}");
}

static void sendJson(AsyncWebServerRequest *request, JsonDocument &doc, int code = 200)
{
    String body;
    if (!jsonToString(doc, body)) // the String could not grow: never send half a document
        return sendNoMemory(request);
    request->send(code, "application/json", body);
}

static void sendOk(AsyncWebServerRequest *request, bool rebootRequired = false)
{
    request->send(200, "application/json", rebootRequired ? "{\"ok\":true,\"rebootRequired\":true}" : "{\"ok\":true}");
}

static void sendError(AsyncWebServerRequest *request, int code, const String &message)
{
    DynamicJsonDocument doc(256);
    doc["ok"] = false;
    doc["error"] = message;
    sendJson(request, doc, code);
}

// ---- authentication ----
// No admin password: everything is open (the UI shows a warning). With a password: a session cookie from POST /api/login (web UI), or HTTP Basic on every
// request (scripts: curl -u user:password). No WWW-Authenticate header on 401, so browsers
// show the UI's login form instead of their own dialog. Static UI files are public.
// Sessions live in RAM (gone after a reboot) and are only touched from the async_tcp task.
static const char SESSION_COOKIE[] = "ttn_session";
static const int SESSION_SLOTS = 8;
static const uint32_t SESSION_IDLE_MS = 12UL * 3600 * 1000;
struct Session
{
    uint8_t token[16];
    uint32_t lastUsedMs;
    bool used;
};
static Session sessions[SESSION_SLOTS];

static bool parseHexToken(const char *in, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++)
    {
        char byte[3] = {in[2 * i], in[2 * i + 1], 0};
        char *end;
        if (!isxdigit((unsigned char)byte[0]) || !isxdigit((unsigned char)byte[1]))
            return false;
        out[i] = strtoul(byte, &end, 16);
    }
    return true;
}

// Index of the session named by the request's cookie, or -1.
static int findSession(AsyncWebServerRequest *request)
{
    const AsyncWebHeader *h = request->getHeader("Cookie");
    if (!h)
        return -1;
    const String &v = h->value();
    String name = String(SESSION_COOKIE) + "=";
    int at = v.indexOf(name);
    while (at > 0 && v[at - 1] != ' ' && v[at - 1] != ';') // "xttn_session=" is another cookie
        at = v.indexOf(name, at + 1);
    uint8_t token[sizeof(Session::token)];
    if (at < 0 || v.length() < (size_t)at + name.length() + 2 * sizeof(token) ||
        !parseHexToken(v.c_str() + at + name.length(), token, sizeof(token)))
        return -1;
    int found = -1;
    uint32_t now = millis();
    for (int i = 0; i < SESSION_SLOTS; i++)
        if (sessions[i].used && now - sessions[i].lastUsedMs < SESSION_IDLE_MS && authEqual(token, sessions[i].token, sizeof(token)))
            found = i;
    if (found >= 0)
        sessions[found].lastUsedMs = now;
    return found;
}

// New session in a free, expired or the least recently used slot; returns the Set-Cookie value.
static String newSession()
{
    uint32_t now = millis();
    int slot = 0;
    for (int i = 0; i < SESSION_SLOTS; i++)
    {
        if (!sessions[i].used || now - sessions[i].lastUsedMs >= SESSION_IDLE_MS)
        {
            slot = i;
            break;
        }
        if (now - sessions[i].lastUsedMs > now - sessions[slot].lastUsedMs)
            slot = i;
    }
    Session &s = sessions[slot];
    esp_fill_random(s.token, sizeof(s.token)); // WiFi is running: true random numbers
    s.lastUsedMs = now;
    s.used = true;
    String cookie = String(SESSION_COOKIE) + "=";
    char h[3];
    for (uint8_t b : s.token)
    {
        snprintf(h, sizeof(h), "%02x", b);
        cookie += h;
    }
    return cookie + "; Path=/; HttpOnly; SameSite=Strict";
}

// "Authorization: Basic base64(user:password)"
static bool basicAuthOk(AsyncWebServerRequest *request)
{
    const AsyncWebHeader *h = request->getHeader("Authorization");
    if (!h || !h->value().startsWith("Basic "))
        return false;
    const String &v = h->value();
    unsigned char buf[128];
    size_t n = 0;
    if (mbedtls_base64_decode(buf, sizeof(buf) - 1, &n, (const unsigned char *)v.c_str() + 6, v.length() - 6) != 0)
        return false;
    buf[n] = 0;
    char *colon = strchr((char *)buf, ':');
    bool ok = false;
    if (colon)
    {
        *colon = 0;
        ok = checkCredentials((const char *)buf, colon + 1);
    }
    memset(buf, 0, sizeof(buf));
    return ok;
}

static bool authenticated(AsyncWebServerRequest *request)
{
    return findSession(request) >= 0 || basicAuthOk(request);
}

// Added to every /api handler except session/login/logout (per handler, not server-wide, so
// no URL spelling can reach a handler without it).
static AsyncMiddlewareFunction apiAuth([](AsyncWebServerRequest *request, ArMiddlewareNext next)
                                       {
                                           if (!authEnabled() || authenticated(request))
                                               return next();
                                           sendError(request, 401, "login required");
                                       });

void applyAuthConfig()
{
    for (Session &s : sessions)
        s.used = false;
}

// Exact URI matching for every API route: a plain server.on("/api/status") also matches
// "/api/status/<anything>" (prefix route) and would shadow the more specific routes.
static AsyncURIMatcher exact(const char *uri) { return AsyncURIMatcher::exact(uri); }

// Route helpers: all of them add apiAuth (postJson: unless `open`).
static void get(const char *uri, size_t docSize, std::function<void(JsonObject)> fill)
{
    server.on(exact(uri), HTTP_GET, [docSize, fill](AsyncWebServerRequest *request)
              {
                  DynamicJsonDocument doc(docSize);
                  if (doc.capacity() == 0) // not allocated: would answer 200 with "null"
                      return sendNoMemory(request);
                  JsonObject root = doc.to<JsonObject>();
                  fill(root);
                  sendJson(request, doc);
              })
        .addMiddleware(&apiAuth);
}

static void post(const char *uri, ArRequestHandlerFunction fn)
{
    server.on(exact(uri), HTTP_POST, fn).addMiddleware(&apiAuth);
}

static void postJson(const char *uri, ArJsonRequestHandlerFunction fn, size_t docSize = 2048, bool open = false)
{
    auto *handler = new AsyncCallbackJsonWebHandler(exact(uri), fn, docSize);
    handler->setMethod(HTTP_POST);
    if (!open)
        handler->addMiddleware(&apiAuth);
    server.addHandler(handler);
}

// Did this request come in through the board's own access point (setup, captive portal)?
static bool viaAccessPoint(AsyncWebServerRequest *request)
{
    return request->client()->localIP() == WiFi.softAPIP();
}

// {viaAp, next: [...]}: what happens after a reboot and where the board is found then
// (reboot-plan.h). The settings are the saved ones: those are in effect after the reboot.
static void sendRebootPlan(AsyncWebServerRequest *request, bool ok)
{
    RebootPlanInput in;
    in.viaAp = viaAccessPoint(request);
    in.apSsidNow = WiFi.softAPSSID().c_str();
    in.apIp = WiFi.softAPIP().toString().c_str();
    xSemaphoreTake(configLock, portMAX_DELAY);
    in.apSsid = nodeConfig.apSsid.c_str();
    in.staSsid = nodeConfig.staSsid.c_str();
    in.hostname = nodeConfig.hostname.c_str();
    xSemaphoreGive(configLock);
#ifdef USE_DISPLAY
    in.display = true; // initWiFi() prints the station IP address there
#endif
    DynamicJsonDocument doc(2048);
    if (doc.capacity() == 0)
        return sendNoMemory(request);
    if (ok)
        doc["ok"] = true;
    doc["viaAp"] = in.viaAp;
    const std::vector<std::string> lines = rebootPlan(in); // the document points into these
    JsonArray next = doc.createNestedArray("next");
    for (const std::string &line : lines)
        next.add(line.c_str());
    sendJson(request, doc);
}

void initWeb()
{
    dnsServer.start(53, "*", WiFi.softAPIP()); // captive portal for access-point clients

    // --- login (public) ---
    server.on(exact("/api/session"), HTTP_GET, [](AsyncWebServerRequest *request)
              {
                  DynamicJsonDocument doc(256);
                  bool enabled = authEnabled();
                  bool loggedIn = enabled && authenticated(request);
                  doc["authEnabled"] = enabled;
                  doc["authenticated"] = loggedIn;
                  doc["access"] = loggedIn || !enabled;
                  sendJson(request, doc);
              });
    postJson("/api/login", [](AsyncWebServerRequest *request, JsonVariant &json)
             {
                 if (!authEnabled())
                     return sendError(request, 409, "no admin password set");
                 if (!checkCredentials(json["user"] | "", json["password"] | ""))
                 {
                     Serial.printf("web: login failed from %s\n", request->client()->remoteIP().toString().c_str());
                     return sendError(request, 401, "wrong user or password");
                 }
                 AsyncWebServerResponse *response = request->beginResponse(200, "application/json", "{\"ok\":true}");
                 response->addHeader("Set-Cookie", newSession());
                 request->send(response);
             }, 512, true);
    server.on(exact("/api/logout"), HTTP_POST, [](AsyncWebServerRequest *request)
              {
                  int i = findSession(request);
                  if (i >= 0)
                      sessions[i].used = false;
                  AsyncWebServerResponse *response = request->beginResponse(200, "application/json", "{\"ok\":true}");
                  response->addHeader("Set-Cookie", String(SESSION_COOKIE) + "=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
                  request->send(response);
              });

    // --- status ---
    get("/api/status", 12288, fullStatusJson);
    get("/api/status/lora", 4096, [](JsonObject o) { addEnvelope(o); loraStatusJson(o.createNestedObject("lora")); });
    get("/api/status/system", 2048, [](JsonObject o) { addEnvelope(o); systemStatusJson(o.createNestedObject("system")); });
    get("/api/status/tasks", 1024, [](JsonObject o) { addEnvelope(o); tasksStatusJson(o.createNestedArray("tasks")); });
    get("/api/status/registry", 2048, [](JsonObject o) { addEnvelope(o); registryStatusJson(o.createNestedObject("registry")); });
    get("/api/status/gps", 1536, [](JsonObject o) { addEnvelope(o); gpsStatusJson(o); });
    get("/api/status/power", 2048, [](JsonObject o) { addEnvelope(o); powerStatusJson(o); });
    get("/api/status/payloads", 4096, [](JsonObject o) { addEnvelope(o); payloadsStatusJson(o); });

    // --- LoRaWAN ---
    get("/api/lora/uplinks", 8192, [](JsonObject o) { addEnvelope(o); lastUplinks.toJson(o.createNestedArray("items"), linkMessageJson); });
    get("/api/lora/downlinks", 8192, [](JsonObject o) { addEnvelope(o); lastDownlinks.toJson(o.createNestedArray("items"), linkMessageJson); });
    post("/api/lora/rejoin", [](AsyncWebServerRequest *request)
         {
             if (RadioLibTask == NULL)
                 return sendError(request, 409, loraNotRunningText());
             loraRequestRejoin();
             sendOk(request);
         });
    postJson("/api/lora/uplink", [](AsyncWebServerRequest *request, JsonVariant &json)
             {
                 if (RadioLibTask == NULL)
                     return sendError(request, 409, loraNotRunningText());
                 int fPort = json["fPort"] | 1;
                 const char *hex = json["hex"] | "01";
                 if (fPort < 1 || fPort > 223)
                     return sendError(request, 400, "fPort: 1-223");
                 uint8_t data[51]; // largest payload at DR0 in EU868
                 size_t len = strlen(hex);
                 if (len % 2 || len / 2 > sizeof(data))
                     return sendError(request, 400, "hex: even number of hex digits, max 51 bytes");
                 for (size_t i = 0; i < len / 2; i++)
                 {
                     char byte[3] = {hex[2 * i], hex[2 * i + 1], 0};
                     char *end;
                     data[i] = strtoul(byte, &end, 16);
                     if (*end)
                         return sendError(request, 400, "hex: invalid digit");
                 }
                 if (!loraQueueUplink(fPort, data, len / 2))
                     return sendError(request, 503, "uplink queue full");
                 sendOk(request);
             });

    // --- payload definitions ---
    get("/api/payloads", 24576, payloadsConfigJson);
    postJson("/api/payloads", [](AsyncWebServerRequest *request, JsonVariant &json)
             {
                 String error;
                 switch (payloadsSave(json["payloads"].as<JsonArrayConst>(), error))
                 {
                 case PayloadsSaveResult::Ok:
                     return sendOk(request);
                 case PayloadsSaveResult::Invalid:
                     return sendError(request, 400, error);
                 case PayloadsSaveResult::TooLarge:
                     return sendError(request, 413, error);
                 case PayloadsSaveResult::NoMemory:
                     return sendError(request, 503, error);
                 case PayloadsSaveResult::StorageFailed:
                     return sendError(request, 507, error);
                 }
             }, 24576);
    get("/api/payloads/suggestions", 12288, [](JsonObject o) { addEnvelope(o); payloadsSuggestionsJson(o); });
    post("/api/payloads/defaults", [](AsyncWebServerRequest *request)
         {
             payloadsResetDefaults();
             sendOk(request);
         });
    postJson("/api/payloads/test", [](AsyncWebServerRequest *request, JsonVariant &json)
             {
                 String error;
                 DynamicJsonDocument out(16384);
                 JsonObject o = out.to<JsonObject>();
                 o["ok"] = true;
                 if (!payloadsTest(json["payload"].as<JsonObjectConst>(), json["input"].as<JsonVariantConst>(),
                                   json["send"] | false, o, error))
                     return sendError(request, 400, error);
                 sendJson(request, out);
             }, 16384);

    // --- configuration and device ---
    get("/api/config", 1536, configToJson);
    postJson("/api/config", [](AsyncWebServerRequest *request, JsonVariant &json)
             {
                 String error;
                 bool reboot = false;
                 if (!json.is<JsonObject>())
                     return sendError(request, 400, "expected a JSON object");
                 bool storageError = false;
                 if (!updateConfigFromJson(json.as<JsonObjectConst>(), error, reboot, &storageError))
                     return sendError(request, storageError ? 507 : 400, error);
                 if (strlen(json["auth"]["password"] | "") == 0)
                     return sendOk(request, reboot);
                 // New password: all sessions were dropped; keep this browser logged in.
                 AsyncWebServerResponse *response = request->beginResponse(200, "application/json",
                     reboot ? "{\"ok\":true,\"rebootRequired\":true}" : "{\"ok\":true}");
                 response->addHeader("Set-Cookie", newSession());
                 request->send(response);
             });
    postJson("/api/time", [](AsyncWebServerRequest *request, JsonVariant &json)
             {
                 uint32_t t = json["time"] | 0;
                 if (t < 1609459200UL) // 2021-01-01
                     return sendError(request, 400, "time: UTC seconds since 1970");
#ifdef USE_RTC
                 rtc.adjust(DateTime(t));
#endif
                 setTime(t);
                 Serial.printf("Clock set to %lu (UTC) via web\n", (unsigned long)t);
                 sendOk(request);
             });
    // GET: what a reboot will do (shown before the user confirms). POST: reboot, same answer.
    server.on(exact("/api/reboot"), HTTP_GET, [](AsyncWebServerRequest *request)
              { sendRebootPlan(request, false); })
        .addMiddleware(&apiAuth);
    post("/api/reboot", [](AsyncWebServerRequest *request)
         {
             Serial.printf("web: reboot requested from %s (%s)\n", request->client()->remoteIP().toString().c_str(),
                           viaAccessPoint(request) ? "access point" : "station network");
             rebootAtMs = (millis() + 1000) | 1; // let the response go out first; never 0 (= none)
             sendRebootPlan(request, true);
         });

    // --- web UI (serveStatic picks <file>.gz automatically) ---
    server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html").setCacheControl("no-cache");

    server.onNotFound([](AsyncWebServerRequest *request)
                      {
                          if (request->url().startsWith("/api/"))
                              return sendError(request, 404, "not found");
                          // Captive portal: send every other URL (OS connectivity checks etc.) to the UI.
                          // Clients on the access point get an absolute URL (their DNS points anywhere),
                          // clients on the station network a relative one.
                          if (viaAccessPoint(request))
                              request->redirect("http://" + WiFi.softAPIP().toString() + "/");
                          else
                              request->redirect("/");
                      });

    server.begin();
}

void webLoop()
{
    dnsServer.processNextRequest();
    if (rebootAtMs && (int32_t)(millis() - rebootAtMs) >= 0)
    {
        Serial.println(F("Rebooting (requested via web UI)"));
        delay(100);
        ESP.restart();
    }
}
