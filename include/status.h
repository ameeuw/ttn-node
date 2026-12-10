#ifndef STATUS_H_
#define STATUS_H_

#include "include.h"

// Status documents shared by the REST API (/api/status/...) and MQTT (<prefix>/status/...).
//
// Conventions for every document produced here:
//   time      UTC seconds since 1970, or null while the device clock is not set
//   uptimeMs  milliseconds since boot (millis()); event/message timestamps use the same clock
//   unknown values are null, never 0
bool deviceTimeValid();
time_t deviceTimeOrZero(); // 0 when not set
void addTime(JsonObject o, const char *key, time_t t); // writes null for 0
void addEnvelope(JsonObject o); // time + uptimeMs

void loraStatusJson(JsonObject out);
void systemStatusJson(JsonObject out);
void tasksStatusJson(JsonArray out);
void registryStatusJson(JsonObject out);
// Writes parent["gps"]: the GPS status, or null on boards without GPS (HAS_GPS)
void gpsStatusJson(JsonObject parent);
// {time, uptimeMs, lora, gps, power, system, payloads, tasks, registry}
void fullStatusJson(JsonObject out);

// One up/downlink in the shape used everywhere: {fPort, bytes[], uptimeMs, time}
void linkMessageJson(JsonObject o, uint8_t fPort, const uint8_t *data, size_t length, uint32_t uptimeMs, time_t time);

extern TaskHandle_t StatusTask;

#endif
