#include "web.h"
#include "config.h"
#include <AsyncJson.h>

static AsyncWebServer server(80);
static DNSServer dnsServer;
static uint32_t rebootAtMs = 0; // 0 = no reboot scheduled

static void sendJson(AsyncWebServerRequest *request, DynamicJsonDocument &doc, int code = 200)
{
    String body;
    serializeJson(doc, body);
    request->send(code, "application/json", body);
}

static void sendError(AsyncWebServerRequest *request, int code, const String &message)
{
    DynamicJsonDocument doc(256);
    doc["ok"] = false;
    doc["error"] = message;
    sendJson(request, doc, code);
}

static void scheduleReboot()
{
    rebootAtMs = millis() + 1000; // let the HTTP response go out first
}

// GET handler that fills a document with one of the status builders (mqtt.cpp).
// Exact URI matching for every API route: a plain server.on("/status") also matches
// "/status/<anything>" (prefix route) and would shadow the more specific routes.
static AsyncURIMatcher exact(const char *uri)
{
    return AsyncURIMatcher::exact(uri);
}

static void onStatus(const char *uri, size_t size, void (*fill)(DynamicJsonDocument &))
{
    server.on(exact(uri), HTTP_GET, [size, fill](AsyncWebServerRequest *request)
              {
                  DynamicJsonDocument doc(size);
                  fill(doc);
                  sendJson(request, doc);
              });
}

static void addJsonPost(const char *uri, ArJsonRequestHandlerFunction fn)
{
    auto *handler = new AsyncCallbackJsonWebHandler(exact(uri), fn, 2048);
    handler->setMethod(HTTP_POST);
    server.addHandler(handler);
}

void initWeb()
{
    dnsServer.start(53, "*", WiFi.softAPIP()); // captive portal for access-point clients

    // --- status (also published to MQTT by the status task) ---
    onStatus("/status", 8192, getStatusJson);
    onStatus("/status/lora", 8192, getLoraStatusJson);
    onStatus("/status/registry", 1024, getRegistryStatusJson);
    onStatus("/status/task", 2048, getTaskStatusJson);
    onStatus("/status/system", 1536, getSystemStatusJson);
    server.on(exact("/lora/lastUplinks"), HTTP_GET, [](AsyncWebServerRequest *request)
              {
                  DynamicJsonDocument doc(8192);
                  lastUplinks.toJson(doc.createNestedArray("last"));
                  sendJson(request, doc);
              });
    server.on(exact("/lora/lastDownlinks"), HTTP_GET, [](AsyncWebServerRequest *request)
              {
                  DynamicJsonDocument doc(8192);
                  lastDownlinks.toJson(doc.createNestedArray("last"));
                  sendJson(request, doc);
              });

    // --- configuration ---
    server.on(exact("/api/config"), HTTP_GET, [](AsyncWebServerRequest *request)
              {
                  DynamicJsonDocument doc(1024);
                  configToJson(doc.to<JsonObject>());
                  sendJson(request, doc);
              });
    addJsonPost("/api/config", [](AsyncWebServerRequest *request, JsonVariant &json)
                {
                    String error;
                    bool reboot = false;
                    if (!json.is<JsonObject>())
                        return sendError(request, 400, "expected a JSON object");
                    if (!updateConfigFromJson(json.as<JsonObjectConst>(), error, reboot))
                        return sendError(request, 400, error);
                    DynamicJsonDocument doc(256);
                    doc["ok"] = true;
                    doc["rebootRequired"] = reboot;
                    sendJson(request, doc);
                });
    server.on(exact("/api/reboot"), HTTP_POST, [](AsyncWebServerRequest *request)
              {
                  scheduleReboot();
                  request->send(200, "application/json", "{\"ok\":true}");
              });

    // --- LoRaWAN control (executed by the LoRaWAN task) ---
    server.on(exact("/api/lora/rejoin"), HTTP_POST, [](AsyncWebServerRequest *request)
              {
                  if (RadioLibTask == NULL)
                      return sendError(request, 409, "LoRaWAN is not running");
                  loraRequestRejoin();
                  request->send(200, "application/json", "{\"ok\":true}");
              });
    addJsonPost("/api/lora/uplink", [](AsyncWebServerRequest *request, JsonVariant &json)
                {
                    if (RadioLibTask == NULL)
                        return sendError(request, 409, "LoRaWAN is not running");
                    uint8_t fPort = json["fPort"] | 1;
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
                    request->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
                });

    // --- legacy command endpoint (set time) ---
    server.on(exact("/command"), HTTP_GET, [](AsyncWebServerRequest *request)
              {
                  if (!request->hasParam("cmd") || request->getParam("cmd")->value() != "CMD_SET_TIME" || !request->hasParam("param"))
                      return request->send(400, "text/plain", "NO VALID CMD!");
                  uint32_t timestamp = request->getParam("param")->value().toInt();
                  Serial.printf("Setting time: %lu\n", (unsigned long)timestamp);
#ifdef USE_RTC
                  rtc.adjust(DateTime(timestamp));
#else
                  setTime(timestamp);
#endif
                  request->send(200, "text/plain", String(timestamp));
              });

    // --- web UI (serveStatic picks <file>.gz automatically) ---
    server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html").setCacheControl("no-cache");

    server.onNotFound([](AsyncWebServerRequest *request)
                      {
                          String url = request->url();
                          if (url.startsWith("/api/") || url.startsWith("/status") || url.startsWith("/lora/"))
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
