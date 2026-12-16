#ifndef PAYLOADS_H_
#define PAYLOADS_H_

#include "include.h"

// Configurable uplink payloads.
//
// A payload definition says where the values come from (source) and how each value is
// packed (fields). Definitions are stored in NVS (namespace "config", key "payloads"),
// edited in the web UI (Payloads tab) or via /api/payloads, and apply immediately.
// Compiled-in defaults: include/default-payloads.h. Codec, TTN formatter and tests:
// payload-formatters/src/codec.js (keep both in sync).
//
//   {id, name, fPort, enabled, source, fields: [{name, path, type, scale, offset}]}
//
// Sources:
//   mqtt      {topic (+/# wildcards), root, minInterval}: a message on a matching topic
//             is encoded at once; the newest one is sent, at most every minInterval s.
//   gps       {interval}: every interval s while there is a fix outside the geofences;
//             with a minimum distance (Settings > GPS) only after moving that far from
//             the last sent position, or as a heartbeat (gps-move.h).
//   interval  {interval}: every interval s.
// gps/interval paths refer to the status document {gps, power, system, lora} (GET /api/status).
// Pseudo paths: $time (UTC, 0 = clock not set), $counter (per payload), $uptime (s).
//
// Fields are packed little endian without padding. Integer types (u8 i8 u16 i16 u32 i32)
// carry lround((value - offset) * scale), clamped; the type's largest value means
// "no value" (path missing, null or not a number). f32/f64: NaN = no value.

#define PAYLOADS_MAX 16
#define PAYLOAD_MAX_FIELDS 32
#define PAYLOAD_MAX_BYTES 222   // EU868 DR4-5; DR3: 115, DR0-2: 51
#define PAYLOADS_MAX_JSON 6144  // stored definitions (compact JSON, bytes); a larger list is rejected
#define PAYLOAD_MAX_INPUT 2048  // largest MQTT message considered (and kept for the UI)
#define SUGGESTIONS_TIMEOUT_S 900 // sensor detection stops this long after the last request

// Load the stored definitions (or the defaults). Call after loadConfig().
void payloadsInit();
// {payloads: [...], limits: {...}, sources: [...], defaults: bool}
void payloadsConfigJson(JsonObject out);
// Validate, store and apply a complete list. Anything but Ok: nothing changes (neither the
// definitions in use nor the stored ones) and `error` says why.
enum class PayloadsSaveResult
{
    Ok,
    Invalid,       // a definition is invalid (HTTP 400)
    TooLarge,      // more than PAYLOADS_MAX_JSON bytes to store (413)
    NoMemory,      // not enough free heap right now (503)
    StorageFailed, // NVS full or not writable (507)
};
PayloadsSaveResult payloadsSave(JsonArrayConst in, String &error);
void payloadsResetDefaults();
// Encode one (possibly unsaved) definition for the web UI. `input` = source data
// (MQTT message or status document); null = the current data of that source.
// Writes {bytes[], size, values{}, input}; `send` also queues the uplink.
bool payloadsTest(JsonObjectConst def, JsonVariantConst input, bool send, JsonObject out, String &error);
// parent["payloads"] = [{id, fPort, enabled, pending, counter, lastInput, lastUplink, note}]
void payloadsStatusJson(JsonObject parent);

// Sensor detection: fields seen in MQTT messages that no definition uses yet, per topic,
// ready to be used as a definition: {timeoutS, overflow, suggestions: [{source: {type, topic,
// root}, uptimeMs, fields: [{name, path, type, scale, value, kind}]}]}.
// Detection (sensor-detect.h, ~3 KB) only runs while this is being asked for: the first call
// starts it (and returns nothing yet), SUGGESTIONS_TIMEOUT_S after the last call it stops.
void payloadsSuggestionsJson(JsonObject out);

// Every MQTT message (any topic) from the broker.
void payloadsOnMqtt(const char *topic, const char *payload, size_t length);
// Status task, once per second: encodes due gps/interval payloads.
void payloadsTick();
// LoRaWAN task: the next pending payload as a linkMessage (caller frees), or NULL. Only called
// when the uplink can be sent now (not while the duty cycle forbids one), so a message that
// has to wait stays pending and is replaced by a newer one.
linkMessage *payloadsTakeUplink();
// LoRaWAN task: the uplink taken for the payload on `fPort` went on air, at the first attempt
// or as a retry. Sets `lastUplink` of the payload and starts `minInterval` of an MQTT source.
void payloadsUplinkSent(uint8_t fPort);
// LoRaWAN task: an enabled payload on `fPort` has a newer message waiting (it replaces a
// failed uplink of that payload that waits for a retry).
bool payloadsPendingOnPort(uint8_t fPort);

#endif
