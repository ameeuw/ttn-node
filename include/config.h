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
    uint64_t joinEui;
    uint64_t devEui;
    uint8_t appKey[16];
    uint8_t nwkKey[16];
    bool hasNwkKey;     // true = LoRaWAN 1.1
    uint32_t uplinkIntervalS;
    bool adr;
};

extern NodeConfig nodeConfig;

void loadConfig();
// Serialise without secrets (keys/passwords are reported as "set" flags only).
void configToJson(JsonObject out);
// Validate and persist the fields present in `in`. Empty secret strings keep the old value.
// Returns false (and sets `error`) if a field is invalid; nothing is saved then.
// `rebootRequired` is set if WiFi or LoRaWAN credentials changed.
bool updateConfigFromJson(JsonObjectConst in, String &error, bool &rebootRequired);

#endif
