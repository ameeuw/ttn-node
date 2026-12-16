#ifndef CONFIG_H_
#define CONFIG_H_

#include "include.h"

// Runtime configuration. Defaults come from keyfiles/lorawan-keys.h and build flags;
// values saved from the web UI live in NVS (namespace "config") and take precedence.
struct NodeConfig
{
    String apSsid;
    String apPassword;  // empty = open access point
    String staSsid;     // empty = station mode off
    String staPassword;
    String hostname;    // mDNS name (<hostname>.local)
    uint8_t apChannel;  // 1-11 (ESP-IDF default country code); ignored in AP+STA mode
    uint64_t joinEui;
    uint64_t devEui;
    uint8_t appKey[16];
    uint8_t nwkKey[16];
    bool hasNwkKey;     // true = LoRaWAN 1.1
    uint32_t uplinkIntervalS;
    bool adr;
    bool singleChannel;        // single-channel network (Tasmota LoRaWAN bridge), see radiolib-node.h
    uint16_t linkCheckEvery;   // LinkCheckReq every N uplinks, 0 = off
    uint8_t linkCheckMaxFail;  // rejoin after this many unanswered link checks in a row
    String mqttPrefix;        // topic prefix: <prefix>/status/lora, <prefix>/lora/uplink, ...
    uint32_t statusIntervalS; // MQTT status publishing, 0 = off
    bool mqttAuth;            // broker requires the admin user/password (needs authHash)
    String authUser;          // web UI/API and MQTT broker
    String authHash;          // PBKDF2 record (auth-hash.h); empty = no password: open access
    uint32_t gpsMinDistanceM; // gps payloads only after moving this far, 0 = off (every interval)
    uint32_t gpsMaxSilenceS;  // with a minimum distance: heartbeat after this many s, 0 = never
};

extern NodeConfig nodeConfig;

// Held while nodeConfig is replaced; take it to read String members from other tasks.
extern SemaphoreHandle_t configLock;
// Thread-safe check of MQTT/HTTP credentials against the stored hash. False if no password
// is set. The first check of a user/password pair runs PBKDF2 (~250 ms); pairs that
// passed are remembered in RAM (keyed HMAC, not the password) until the password changes.
bool checkCredentials(const char *user, const char *password);
// True once an admin password is set. Without one the web UI/API are open to everyone on the
// network (as before passwords existed); the UI shows a warning.
bool authEnabled();
// True if MQTT clients must log in (Settings > MQTT, off by default; only with a password).
bool mqttAuthRequired();

void loadConfig();
// Serialise without secrets (keys/passwords are reported as "set" flags only).
void configToJson(JsonObject out);
// Validate and persist the fields present in `in`. Empty secret strings keep the old value.
// Returns false (and sets `error`) if a field is invalid; nothing is saved then.
// `rebootRequired` is set if WiFi or LoRaWAN credentials changed. Other settings
// (interval, ADR, MQTT, authentication, GPS) apply immediately.
// `storageError` (optional) is set if the fields were valid but writing them to NVS failed:
// the running settings are unchanged then, flash may hold some of the new values.
bool updateConfigFromJson(JsonObjectConst in, String &error, bool &rebootRequired, bool *storageError = nullptr);

#endif
