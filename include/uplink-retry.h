#ifndef UPLINK_RETRY_H_
#define UPLINK_RETRY_H_

// Retry of uplinks that failed for a temporary reason (README: LoRaWAN > Uplink retries).
//
// Pure logic without Arduino/FreeRTOS, so it is unit-tested on the host
// (test/test_uplink_retry, `pio test -e native`). Only RadioLib's status codes are used.
// The LoRaWAN task owns the one instance (radiolib-node.cpp); not thread-safe.
//
// A few slots, at most one per fPort (one fPort = one payload definition, so the newest
// message of a payload replaces an older one waiting for a retry). Each slot holds a copy of
// the frame payload, the number of failed attempts and when the first attempt failed. A
// slot is dropped after `maxRetries` retries or when it is older than `maxAgeMs`. The wait
// before a retry doubles each time (backoff, backoff x 2, ...) up to `maxBackoffMs` and is
// never shorter than the caller's minimum (the duty-cycle wait).
//
// Waiting for the duty cycle is not a failed attempt: nextUplink() hands out nothing while
// the duty cycle forbids an uplink, so every message stays where it is and no retry is used
// up, also with retries off.

#include <stdint.h>
#include <string.h>

// RadioLib status codes: include RadioLib first. (Not <TypeDef.h> here: on a case-insensitive
// file system that name also finds the project's include/typedef.h.)
#ifndef RADIOLIB_ERR_UPLINK_UNAVAILABLE
#error "include RadioLib.h (or its TypeDef.h) before uplink-retry.h"
#endif

#define UPLINK_RETRY_MAX_BYTES 222 // = PAYLOAD_MAX_BYTES (EU868 DR4-5)

// Did the uplink fail for a reason that can go away by itself?
//   temporary: duty cycle / no free channel (nothing was sent), radio busy or a TX timeout
//              (the frame may not have left the radio; RadioLib has burnt the frame counter).
//   permanent: payload too long or invalid fPort for the data rate, not joined, dwell time,
//              and every error after the transmission (Rx windows, MIC, downlink parsing):
//              the uplink went out, sending it again would only duplicate it.
inline bool uplinkErrorIsTemporary(int16_t state)
{
    switch (state)
    {
    case RADIOLIB_ERR_UPLINK_UNAVAILABLE:   // duty cycle (timeUntilUplink() > 0)
    case RADIOLIB_ERR_NO_CHANNEL_AVAILABLE: // no enabled channel free under the duty cycle
    case RADIOLIB_ERR_TX_TIMEOUT:           // TxDone did not come
    case RADIOLIB_ERR_SPI_CMD_TIMEOUT:      // radio busy (SX126x BUSY line stuck)
    case RADIOLIB_ERR_SPI_CMD_FAILED:
        return true;
    default:
        return false;
    }
}

// Did the uplink go on air? `launched`: the radio started a transmission during the attempt.
// Yes when RadioLib reports success, and when it reports an error that is not temporary after
// the transmission (Rx windows, MIC, downlink parsing). No when the uplink was refused before
// (duty cycle, too long, not joined) or the transmission itself failed (TX timeout: retried).
inline bool uplinkWentOut(int16_t state, bool launched)
{
    return state >= RADIOLIB_ERR_NONE || (launched && !uplinkErrorIsTemporary(state));
}

// What is left at `nowMs` of a wait of `waitMs` that was measured at `atMs` (duty cycle).
inline uint32_t remainingMs(uint32_t waitMs, uint32_t atMs, uint32_t nowMs)
{
    uint32_t elapsed = nowMs - atMs;
    return elapsed < waitMs ? waitMs - elapsed : 0;
}

struct UplinkRetryConfig
{
    uint8_t maxRetries;    // retries after the first attempt; 0 = no retries
    uint32_t backoffMs;    // wait before the first retry, doubled for each further one
    uint32_t maxBackoffMs; // cap of the doubling
    uint32_t maxAgeMs;     // give up this long after the first failure
};

struct UplinkRetryStats
{
    uint32_t queued;     // failures taken into a slot (temporary error)
    uint32_t retried;    // retries handed out for sending
    uint32_t succeeded;  // retries that went out
    uint32_t superseded; // replaced by a newer message on the same fPort
    uint32_t dropped;    // given up: retries used up, too old, slots full, permanent error on retry
};

// Where the uplink picked by nextUplink() comes from.
enum UplinkSource : uint8_t
{
    UPLINK_NONE,   // nothing to send now
    UPLINK_MANUAL, // queued by hand (web UI/API)
    UPLINK_RETRY,  // a failed uplink that is due again
    UPLINK_PAYLOAD // the pending message of a payload definition
};

// One uplink being sent: a fresh message (failures 0) or a retry taken from a slot.
struct UplinkRetryEntry
{
    uint8_t fPort;
    uint8_t length;
    uint8_t source;    // UPLINK_MANUAL or UPLINK_PAYLOAD: where it came from, kept for a retry
    uint8_t failures;  // failed attempts so far
    uint32_t firstMs;  // when the first attempt failed
    uint32_t dueMs;    // earliest retry
    uint8_t data[UPLINK_RETRY_MAX_BYTES];
};

template <uint8_t SLOTS>
class UplinkRetry
{
public:
    explicit UplinkRetry(const UplinkRetryConfig &config) : cfg(config) {}

    // The attempt `e` failed with `state` at `nowMs`. A temporary error keeps it for a retry
    // in at least `minWaitMs` (duty cycle). Returns true when a retry is scheduled.
    bool failed(const UplinkRetryEntry &e, int16_t state, uint32_t nowMs, uint32_t minWaitMs)
    {
        if (!uplinkErrorIsTemporary(state))
        {
            if (e.failures)
                st.dropped++; // a retry ran into a permanent error
            return false;
        }
        uint32_t first = e.failures ? e.firstMs : nowMs;
        uint8_t failures = e.failures + 1;
        if (failures > cfg.maxRetries || nowMs - first >= cfg.maxAgeMs || e.length > UPLINK_RETRY_MAX_BYTES)
        {
            st.dropped++;
            return false;
        }
        uint32_t wait = backoff(failures);
        if (wait < minWaitMs)
            wait = minWaitMs;

        // newest wins per fPort; else a free slot; else the oldest one makes room
        int8_t slot = find(e.fPort);
        if (slot >= 0)
            st.superseded++;
        else
        {
            for (uint8_t i = 0; i < SLOTS && slot < 0; i++)
                if (!used[i])
                    slot = i;
            if (slot < 0)
            {
                slot = 0;
                for (uint8_t i = 1; i < SLOTS; i++)
                    if ((int32_t)(slots[i].firstMs - slots[slot].firstMs) < 0)
                        slot = i;
                st.dropped++;
            }
        }
        UplinkRetryEntry &s = slots[slot];
        s.fPort = e.fPort;
        s.length = e.length;
        s.source = e.source;
        memcpy(s.data, e.data, e.length);
        s.failures = failures;
        s.firstMs = first;
        s.dueMs = nowMs + wait;
        used[slot] = true;
        st.queued++;
        return true;
    }

    // A fresh message for `fPort` is about to be sent: it replaces a waiting retry.
    void supersede(uint8_t fPort)
    {
        int8_t slot = find(fPort);
        if (slot < 0)
            return;
        used[slot] = false;
        st.superseded++;
    }

    // Could a failed uplink on `fPort` be kept without replacing a waiting one? (Manual
    // uplinks stay queued meanwhile, so none of a burst replaces the retry of another.)
    bool room(uint8_t fPort) const { return find(fPort) < 0 && pending() < SLOTS; }

    // A retry taken with takeDue() is not sent: a newer message for its fPort is waiting.
    void discard(const UplinkRetryEntry &) { st.superseded++; }

    // Drop slots that are too old; then copy the retry that is due longest (if any) into
    // `out` and free its slot.
    bool takeDue(uint32_t nowMs, UplinkRetryEntry &out)
    {
        int8_t best = -1;
        for (uint8_t i = 0; i < SLOTS; i++)
        {
            if (!used[i])
                continue;
            if (nowMs - slots[i].firstMs >= cfg.maxAgeMs)
            {
                used[i] = false;
                st.dropped++;
                continue;
            }
            if ((int32_t)(nowMs - slots[i].dueMs) < 0)
                continue;
            if (best < 0 || (int32_t)(slots[i].dueMs - slots[best].dueMs) < 0)
                best = i;
        }
        if (best < 0)
            return false;
        out = slots[best];
        used[best] = false;
        st.retried++;
        return true;
    }

    // `e` was sent (RadioLib accepted and transmitted it).
    void sent(const UplinkRetryEntry &e)
    {
        if (e.failures)
            st.succeeded++;
    }

    uint8_t pending() const
    {
        uint8_t n = 0;
        for (uint8_t i = 0; i < SLOTS; i++)
            n += used[i];
        return n;
    }

    // ms until the next retry is due (0 = due now), or UINT32_MAX when none is waiting.
    uint32_t nextDueInMs(uint32_t nowMs) const
    {
        uint32_t next = UINT32_MAX;
        for (uint8_t i = 0; i < SLOTS; i++)
        {
            if (!used[i])
                continue;
            int32_t in = (int32_t)(slots[i].dueMs - nowMs);
            uint32_t wait = in > 0 ? (uint32_t)in : 0;
            if (wait < next)
                next = wait;
        }
        return next;
    }

    const UplinkRetryStats &stats() const { return st; }
    const UplinkRetryConfig &config() const { return cfg; }

    // Wait before retry number `n` (1 = first retry).
    uint32_t backoff(uint8_t n) const
    {
        uint32_t wait = cfg.backoffMs;
        for (uint8_t i = 1; i < n && wait < cfg.maxBackoffMs; i++)
            wait *= 2;
        return wait < cfg.maxBackoffMs ? wait : cfg.maxBackoffMs;
    }

private:
    int8_t find(uint8_t fPort) const
    {
        for (uint8_t i = 0; i < SLOTS; i++)
            if (used[i] && slots[i].fPort == fPort)
                return i;
        return -1;
    }

    UplinkRetryConfig cfg;
    UplinkRetryEntry slots[SLOTS] = {};
    bool used[SLOTS] = {};
    UplinkRetryStats st = {};
};

// The next uplink to send, copied into `out`, or UPLINK_NONE. The LoRaWAN task calls it for
// every uplink (radiolib-node.cpp); the host tests run it against fake sources.
//
// `dutyWaitMs` > 0 (the duty cycle forbids an uplink): nothing is taken. Manual uplinks stay
// queued, payload messages stay pending (a newer one replaces the waiting one) and retries stay
// in their slots, until the caller asks again after the wait.
// Else: manual uplinks first, then the retry that is due longest, then the payload that has
// waited longest. A fresh payload message replaces a retry on its fPort (newest wins); a
// manual uplink replaces nothing: it stays queued while a retry waits on its fPort or all
// slots are in use (room()).
//
// `Q` (the task's queue and the payloads; fakes in the tests) provides:
//   bool peekManual(uint8_t &fPort)          fPort of the first queued manual uplink, if any
//   bool takeManual(UplinkRetryEntry &out)   remove it: fPort, length, data
//   bool payloadPending(uint8_t fPort)       a payload on that fPort has a message waiting
//   bool takePayload(UplinkRetryEntry &out)  take the longest waiting one: fPort, length, data
template <uint8_t SLOTS, class Q>
UplinkSource nextUplink(UplinkRetry<SLOTS> &retry, Q &q, uint32_t nowMs, uint32_t dutyWaitMs, UplinkRetryEntry &out)
{
    if (dutyWaitMs > 0)
        return UPLINK_NONE;
    uint8_t fPort;
    if (q.peekManual(fPort) && retry.room(fPort) && q.takeManual(out))
    {
        out.source = UPLINK_MANUAL;
        out.failures = 0;
        return UPLINK_MANUAL;
    }
    while (retry.takeDue(nowMs, out))
    {
        if (!q.payloadPending(out.fPort))
            return UPLINK_RETRY;
        retry.discard(out); // a newer message of that payload is waiting
    }
    if (q.takePayload(out))
    {
        retry.supersede(out.fPort);
        out.source = UPLINK_PAYLOAD;
        out.failures = 0;
        return UPLINK_PAYLOAD;
    }
    return UPLINK_NONE;
}

#endif // UPLINK_RETRY_H_
