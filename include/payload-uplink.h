#ifndef PAYLOAD_UPLINK_H_
#define PAYLOAD_UPLINK_H_

// Uplink state of one payload definition: is a message waiting, when was one handed to the
// LoRaWAN task, when was one really transmitted (README: Uplink payloads).
//
// Pure logic without Arduino/FreeRTOS, unit-tested on the host (test/test_payload_uplink,
// `pio test -e native`). payloads.cpp keeps one per definition, under its lock.
//
// Two different moments:
//   taken:       the LoRaWAN task took the message. That starts the interval of gps/interval
//                sources (the next message is encoded `interval` later).
//   transmitted: the uplink went on air (the LoRaWAN task reports it, also when it went out
//                as a retry). Only that is shown as `lastUplink` and only that starts
//                `minInterval` of MQTT sources. A message that waits for the duty cycle is
//                neither: it stays pending and a newer one replaces it.

#include <stdint.h>

struct PayloadUplinkState
{
    bool pending = false;        // a message waits to be taken; a newer one replaces it
    uint32_t pendingSinceMs = 0; // since when (kept when a newer message replaces it)
    bool taken = false;          // handed to the LoRaWAN task at least once since boot
    uint32_t takenMs = 0;
    bool sent = false;           // transmitted at least once since boot
    uint32_t lastUplinkMs = 0;

    // A new message was encoded.
    void store(uint32_t nowMs)
    {
        if (!pending)
            pendingSinceMs = nowMs;
        pending = true;
    }

    // gps/interval sources: is it time to encode the next message?
    bool due(uint32_t nowMs, uint32_t intervalMs) const
    {
        return !pending && !(taken && nowMs - takenMs < intervalMs);
    }

    // MQTT sources: less than `minIntervalMs` since the last transmission; the pending message
    // keeps waiting.
    bool rateLimited(uint32_t nowMs, uint32_t minIntervalMs) const
    {
        return sent && nowMs - lastUplinkMs < minIntervalMs;
    }

    // The LoRaWAN task takes the pending message.
    void take(uint32_t nowMs)
    {
        pending = false;
        taken = true;
        takenMs = nowMs;
    }

    // An uplink of this payload went on air.
    void transmitted(uint32_t nowMs)
    {
        sent = true;
        lastUplinkMs = nowMs;
    }

    // Seconds until the next uplink may be queued (status); 0 = now.
    uint32_t nextInS(uint32_t nowMs, uint32_t intervalS, bool mqtt) const
    {
        bool started = mqtt ? sent : taken;
        if (!started || !intervalS)
            return 0;
        uint32_t elapsed = (nowMs - (mqtt ? lastUplinkMs : takenMs)) / 1000;
        return elapsed >= intervalS ? 0 : intervalS - elapsed;
    }
};

#endif // PAYLOAD_UPLINK_H_
