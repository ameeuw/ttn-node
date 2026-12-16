#ifndef LORA_KEYS_H_
#define LORA_KEYS_H_

// Has this node been given LoRaWAN keys?
//
// A board without keys must not transmit: an image built from the example key file (all
// zeros) would send join requests with DevEUI 0 for ever, and a network that knows an all-zero
// key accepts them (seen with a local network server). The node therefore keeps the radio
// asleep until keys are there (README: "Without keys").
//
// "Keys entered" means
//   OTAA: DevEUI is not 0, and AppKey is not all zeros; with a NwkKey configured (LoRaWAN 1.1)
//         that one must not be all zeros either. JoinEUI may be 0 (TTN accepts that).
//   ABP:  DevAddr is not 0, NwkSKey and AppSKey are not all zeros.
// An all-zero key is the value of the example key file, never a real key.
//
// Pure logic without Arduino/RadioLib, unit-tested on the host (test/test_lora_keys,
// `pio test -e native`).

#include <stddef.h>
#include <stdint.h>

enum class LoraKeys : uint8_t
{
    Ready,   // everything needed to activate is there
    DevEui,  // OTAA: DevEUI is 0
    AppKey,  // OTAA: AppKey is all zeros
    NwkKey,  // OTAA, LoRaWAN 1.1: NwkKey is all zeros
    DevAddr, // ABP: DevAddr is 0
    NwkSKey, // ABP: NwkSKey is all zeros
    AppSKey, // ABP: AppSKey is all zeros
};

inline bool loraKeyIsSet(const uint8_t *key, size_t length = 16)
{
    if (!key)
        return false;
    uint8_t any = 0;
    for (size_t i = 0; i < length; i++)
        any |= key[i];
    return any != 0;
}

// What is missing for an OTAA join (the first missing value), or Ready.
inline LoraKeys loraOtaaKeys(uint64_t devEui, const uint8_t *appKey, bool hasNwkKey, const uint8_t *nwkKey)
{
    if (devEui == 0)
        return LoraKeys::DevEui;
    if (!loraKeyIsSet(appKey))
        return LoraKeys::AppKey;
    if (hasNwkKey && !loraKeyIsSet(nwkKey))
        return LoraKeys::NwkKey;
    return LoraKeys::Ready;
}

// What is missing for ABP, or Ready.
inline LoraKeys loraAbpKeys(uint32_t devAddr, const uint8_t *nwkSKey, const uint8_t *appSKey)
{
    if (devAddr == 0)
        return LoraKeys::DevAddr;
    if (!loraKeyIsSet(nwkSKey))
        return LoraKeys::NwkSKey;
    if (!loraKeyIsSet(appSKey))
        return LoraKeys::AppSKey;
    return LoraKeys::Ready;
}

// Name of the missing value as used in the API (status `lora.keys.missing`); nullptr if Ready.
inline const char *loraKeysMissing(LoraKeys k)
{
    switch (k)
    {
    case LoraKeys::DevEui: return "devEui";
    case LoraKeys::AppKey: return "appKey";
    case LoraKeys::NwkKey: return "nwkKey";
    case LoraKeys::DevAddr: return "devAddr";
    case LoraKeys::NwkSKey: return "nwkSKey";
    case LoraKeys::AppSKey: return "appSKey";
    default: return nullptr;
    }
}

// May the radio transmit at all? Only with keys.
inline bool loraMayTransmit(LoraKeys k) { return k == LoraKeys::Ready; }

#endif
