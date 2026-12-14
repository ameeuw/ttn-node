#include "web.h"
#include "config.h"
#include "status.h"
#include <AsyncJson.h>

static AsyncWebServer server(80);
static DNSServer dnsServer;
static AsyncAuthenticationMiddleware authMiddleware;
static uint32_t rebootAtMs = 0; // 0 = no reboot scheduled

static void sendJson(AsyncWebServerRequest *request, JsonDocument &doc, int code = 200)
{
    String body;
    serializeJson(doc, body);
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

// Exact URI matching for every API route: a plain server.on("/api/status") also matches
// "/api/status/<anything>" (prefix route) and would shadow the more specific routes.
static AsyncURIMatcher exact(const char *uri) { return AsyncURIMatcher::exact(uri); }

static void get(const char *uri, size_t docSize, std::function<void(JsonObject)> fill)
{
    server.on(exact(uri), HTTP_GET, [docSize, fill](AsyncWebServerRequest *request)
              {
                  DynamicJsonDocument doc(docSize);
                  JsonObject root = doc.to<JsonObject>();
                  fill(root);
                  sendJson(request, doc);
              });
}

static void postJson(const char *uri, ArJsonRequestHandlerFunction fn, size_t docSize = 2048)
{
    auto *handler = new AsyncCallbackJsonWebHandler(exact(uri), fn, docSize);
    handler->setMethod(HTTP_POST);
    server.addHandler(handler);
}

void applyAuthConfig()
{
    xSemaphoreTake(configLock, portMAX_DELAY);
    String user = nodeConfig.authUser, password = nodeConfig.authPassword;
    xSemaphoreGive(configLock);
    authMiddleware.setUsername(user.c_str());
    authMiddleware.setPassword(password.c_str());
    // Digest: the password never crosses the (unencrypted) network in clear text.
    authMiddleware.setAuthType(password.length() ? AsyncAuthType::AUTH_DIGEST : AsyncAuthType::AUTH_NONE);
    if (password.length())
        authMiddleware.generateHash();
}

void initWeb()
{
    dnsServer.start(53, "*", WiFi.softAPIP()); // captive portal for access-point clients

    authMiddleware.setRealm("ttn-node");
    authMiddleware.setAuthFailureMessage("Authentication required");
    applyAuthConfig();
    server.addMiddleware(&authMiddleware); // everything: UI files and API

    // --- status ---
    get("/api/status", 12288, fullStatusJson);
    get("/api/status/lora", 4096, [](JsonObject o) { addEnvelope(o); loraStatusJson(o.createNestedObject("lora")); });
    get("/api/status/system", 2048, [](JsonObject o) { addEnvelope(o); systemStatusJson(o.createNestedObject("system")); });
    get("/api/status/tasks", 1024, [](JsonObject o) { addEnvelope(o); tasksStatusJson(o.createNestedArray("tasks")); });
    get("/api/status/registry", 2048, [](JsonObject o) { addEnvelope(o); registryStatusJson(o.createNestedObject("registry")); });
    get("/api/status/gps", 1024, [](JsonObject o) { addEnvelope(o); gpsStatusJson(o); });
    get("/api/status/power", 2048, [](JsonObject o) { addEnvelope(o); powerStatusJson(o); });
    get("/api/status/payloads", 4096, [](JsonObject o) { addEnvelope(o); payloadsStatusJson(o); });

    // --- LoRaWAN ---
    get("/api/lora/uplinks", 8192, [](JsonObject o) { addEnvelope(o); lastUplinks.toJson(o.createNestedArray("items"), linkMessageJson); });
    get("/api/lora/downlinks", 8192, [](JsonObject o) { addEnvelope(o); lastDownlinks.toJson(o.createNestedArray("items"), linkMessageJson); });
    server.on(exact("/api/lora/rejoin"), HTTP_POST, [](AsyncWebServerRequest *request)
              {
                  if (RadioLibTask == NULL)
                      return sendError(request, 409, "LoRaWAN is not running");
                  loraRequestRejoin();
                  sendOk(request);
              });
    postJson("/api/lora/uplink", [](AsyncWebServerRequest *request, JsonVariant &json)
             {
                 if (RadioLibTask == NULL)
                     return sendError(request, 409, "LoRaWAN is not running");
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
                 if (!payloadsSave(json["payloads"].as<JsonArrayConst>(), error))
                     return sendError(request, 400, error);
                 sendOk(request);
             }, 24576);
    get("/api/payloads/suggestions", 12288, [](JsonObject o) { addEnvelope(o); payloadsSuggestionsJson(o); });
    server.on(exact("/api/payloads/defaults"), HTTP_POST, [](AsyncWebServerRequest *request)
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
    get("/api/config", 1024, configToJson);
    postJson("/api/config", [](AsyncWebServerRequest *request, JsonVariant &json)
             {
                 String error;
                 bool reboot = false;
                 if (!json.is<JsonObject>())
                     return sendError(request, 400, "expected a JSON object");
                 if (!updateConfigFromJson(json.as<JsonObjectConst>(), error, reboot))
                     return sendError(request, 400, error);
                 sendOk(request, reboot);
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
    server.on(exact("/api/reboot"), HTTP_POST, [](AsyncWebServerRequest *request)
              {
                  rebootAtMs = millis() + 1000; // let the response go out first
                  sendOk(request);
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
                          if (request->client()->localIP() == WiFi.softAPIP())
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
