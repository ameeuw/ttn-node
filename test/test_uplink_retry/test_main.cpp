// Host tests for the uplink retry logic (include/uplink-retry.h): pio test -e native
#include <unity.h>
#include RADIOLIB_TYPEDEF_H // RadioLib status codes (platformio.ini, env:native)
#include "uplink-retry.h"

static const UplinkRetryConfig CFG = {3, 30000, 100000, 900000}; // 3 retries, 30 s doubling to 100 s, 15 min

static UplinkRetryEntry fresh(uint8_t fPort, uint8_t byte)
{
    UplinkRetryEntry e = {};
    e.fPort = fPort;
    e.length = 2;
    e.data[0] = byte;
    e.data[1] = byte;
    return e;
}

void setUp() {}
void tearDown() {}

void test_classification()
{
    TEST_ASSERT_TRUE(uplinkErrorIsTemporary(RADIOLIB_ERR_UPLINK_UNAVAILABLE));
    TEST_ASSERT_TRUE(uplinkErrorIsTemporary(RADIOLIB_ERR_NO_CHANNEL_AVAILABLE));
    TEST_ASSERT_TRUE(uplinkErrorIsTemporary(RADIOLIB_ERR_TX_TIMEOUT));
    TEST_ASSERT_TRUE(uplinkErrorIsTemporary(RADIOLIB_ERR_SPI_CMD_TIMEOUT));
    TEST_ASSERT_FALSE(uplinkErrorIsTemporary(RADIOLIB_ERR_PACKET_TOO_LONG));
    TEST_ASSERT_FALSE(uplinkErrorIsTemporary(RADIOLIB_ERR_INVALID_PORT));
    TEST_ASSERT_FALSE(uplinkErrorIsTemporary(RADIOLIB_ERR_NETWORK_NOT_JOINED));
    TEST_ASSERT_FALSE(uplinkErrorIsTemporary(RADIOLIB_ERR_NO_RX_WINDOW)); // after TX: was sent
    TEST_ASSERT_FALSE(uplinkErrorIsTemporary(RADIOLIB_ERR_NONE));
}

void test_permanent_error_not_kept()
{
    UplinkRetry<4> r(CFG);
    TEST_ASSERT_FALSE(r.failed(fresh(10, 1), RADIOLIB_ERR_PACKET_TOO_LONG, 1000, 0));
    TEST_ASSERT_EQUAL(0, r.pending());
    TEST_ASSERT_EQUAL(0, r.stats().dropped); // a fresh message with a permanent error is not a retry
}

void test_backoff_and_max_retries()
{
    UplinkRetry<4> r(CFG);
    UplinkRetryEntry e = fresh(10, 1);
    uint32_t now = 1000;
    TEST_ASSERT_TRUE(r.failed(e, RADIOLIB_ERR_TX_TIMEOUT, now, 0));
    TEST_ASSERT_EQUAL_UINT32(30000, r.nextDueInMs(now));
    TEST_ASSERT_FALSE(r.takeDue(now + 29999, e)); // not yet
    uint32_t expected[] = {60000, 100000};        // doubled, then capped
    for (int i = 0; i < 2; i++)
    {
        now += r.nextDueInMs(now);
        TEST_ASSERT_TRUE(r.takeDue(now, e));
        TEST_ASSERT_EQUAL(i + 1, e.failures);
        TEST_ASSERT_EQUAL_UINT8(1, e.data[0]);
        TEST_ASSERT_TRUE(r.failed(e, RADIOLIB_ERR_TX_TIMEOUT, now, 0));
        TEST_ASSERT_EQUAL_UINT32(expected[i], r.nextDueInMs(now));
    }
    now += r.nextDueInMs(now);
    TEST_ASSERT_TRUE(r.takeDue(now, e));
    TEST_ASSERT_FALSE(r.failed(e, RADIOLIB_ERR_TX_TIMEOUT, now, 0)); // 3 retries used up
    TEST_ASSERT_EQUAL(0, r.pending());
    TEST_ASSERT_EQUAL(3, r.stats().retried);
    TEST_ASSERT_EQUAL(1, r.stats().dropped);
}

void test_duty_cycle_wait_is_minimum()
{
    UplinkRetry<4> r(CFG);
    TEST_ASSERT_TRUE(r.failed(fresh(10, 1), RADIOLIB_ERR_UPLINK_UNAVAILABLE, 0, 45000));
    TEST_ASSERT_EQUAL_UINT32(45000, r.nextDueInMs(0));
}

// A burst of manual uplinks on one fPort that runs into the duty cycle: the first deferred one
// takes the slot, the next stays queued (room() is false) until that retry was handed out.
void test_room_keeps_a_burst()
{
    UplinkRetry<2> r(CFG);
    UplinkRetryEntry e;
    TEST_ASSERT_TRUE(r.room(10));
    TEST_ASSERT_TRUE(r.failed(fresh(10, 1), RADIOLIB_ERR_UPLINK_UNAVAILABLE, 0, 67000));
    TEST_ASSERT_FALSE(r.room(10)); // would replace the waiting one
    TEST_ASSERT_TRUE(r.room(11));
    TEST_ASSERT_TRUE(r.failed(fresh(11, 2), RADIOLIB_ERR_UPLINK_UNAVAILABLE, 0, 67000));
    TEST_ASSERT_FALSE(r.room(12)); // all slots in use: would evict the oldest
    TEST_ASSERT_TRUE(r.takeDue(67000, e));
    TEST_ASSERT_EQUAL(10, e.fPort);
    r.sent(e);
    TEST_ASSERT_TRUE(r.room(10));
    TEST_ASSERT_EQUAL(0, r.stats().superseded);
    TEST_ASSERT_EQUAL(0, r.stats().dropped);
    TEST_ASSERT_EQUAL(1, r.stats().succeeded);
}

void test_remaining_ms()
{
    TEST_ASSERT_EQUAL_UINT32(67000, remainingMs(67000, 1000, 1000));
    TEST_ASSERT_EQUAL_UINT32(7000, remainingMs(67000, 1000, 61000));
    TEST_ASSERT_EQUAL_UINT32(0, remainingMs(67000, 1000, 68000));
    TEST_ASSERT_EQUAL_UINT32(0, remainingMs(67000, 1000, 500000));
    TEST_ASSERT_EQUAL_UINT32(0, remainingMs(0, 1000, 1000));                 // no duty cycle
    TEST_ASSERT_EQUAL_UINT32(1000, remainingMs(5000, 0xFFFFF060u, 0)); // millis() wrapped, 4 s later
}

void test_success_counted()
{
    UplinkRetry<4> r(CFG);
    UplinkRetryEntry e = fresh(10, 1);
    r.failed(e, RADIOLIB_ERR_TX_TIMEOUT, 0, 0);
    TEST_ASSERT_TRUE(r.takeDue(30000, e));
    r.sent(e);
    TEST_ASSERT_EQUAL(1, r.stats().succeeded);
    TEST_ASSERT_EQUAL(0, r.pending());
}

void test_max_age()
{
    UplinkRetry<4> r(CFG);
    UplinkRetryEntry e = fresh(10, 1);
    r.failed(e, RADIOLIB_ERR_TX_TIMEOUT, 0, 0);
    TEST_ASSERT_FALSE(r.takeDue(900000, e)); // e.g. a long rejoin: too old now
    TEST_ASSERT_EQUAL(0, r.pending());
    TEST_ASSERT_EQUAL(1, r.stats().dropped);
}

void test_newest_wins_per_fport()
{
    UplinkRetry<4> r(CFG);
    UplinkRetryEntry e;
    r.failed(fresh(10, 1), RADIOLIB_ERR_TX_TIMEOUT, 0, 0);
    r.failed(fresh(11, 2), RADIOLIB_ERR_TX_TIMEOUT, 0, 0);
    r.supersede(10); // a fresh message on fPort 10 is being sent
    TEST_ASSERT_EQUAL(1, r.pending());
    r.failed(fresh(11, 3), RADIOLIB_ERR_TX_TIMEOUT, 1000, 0); // newer failure on fPort 11 replaces
    TEST_ASSERT_EQUAL(1, r.pending());
    TEST_ASSERT_TRUE(r.takeDue(100000, e));
    TEST_ASSERT_EQUAL_UINT8(11, e.fPort);
    TEST_ASSERT_EQUAL_UINT8(3, e.data[0]);
    TEST_ASSERT_EQUAL(2, r.stats().superseded);
}

void test_full_evicts_oldest()
{
    UplinkRetry<2> r(CFG);
    UplinkRetryEntry e;
    r.failed(fresh(1, 1), RADIOLIB_ERR_TX_TIMEOUT, 0, 0);
    r.failed(fresh(2, 2), RADIOLIB_ERR_TX_TIMEOUT, 10, 0);
    r.failed(fresh(3, 3), RADIOLIB_ERR_TX_TIMEOUT, 20, 0);
    TEST_ASSERT_EQUAL(2, r.pending());
    TEST_ASSERT_EQUAL(1, r.stats().dropped);
    TEST_ASSERT_TRUE(r.takeDue(100000, e));
    TEST_ASSERT_EQUAL_UINT8(2, e.fPort); // due first; fPort 1 was evicted
    TEST_ASSERT_TRUE(r.takeDue(100000, e));
    TEST_ASSERT_EQUAL_UINT8(3, e.fPort);
}

void test_millis_wraparound()
{
    UplinkRetry<4> r(CFG);
    UplinkRetryEntry e;
    uint32_t now = 0xFFFFF000UL;
    r.failed(fresh(10, 1), RADIOLIB_ERR_TX_TIMEOUT, now, 0);
    TEST_ASSERT_FALSE(r.takeDue(now + 1000, e));
    TEST_ASSERT_TRUE(r.takeDue(now + 30000, e)); // past the wrap
}

void test_disabled()
{
    UplinkRetryConfig off = CFG;
    off.maxRetries = 0;
    UplinkRetry<4> r(off);
    TEST_ASSERT_FALSE(r.failed(fresh(10, 1), RADIOLIB_ERR_TX_TIMEOUT, 0, 0));
    TEST_ASSERT_EQUAL(0, r.pending());
}

// ---------------------------------------------------------------------------
// nextUplink(): what the LoRaWAN task sends next. FakeNode stands for RadioLib (duty cycle:
// silent for `dutyMs` after a transmission), Sources for uplinkQueue and the payloads.
// ---------------------------------------------------------------------------
struct Sources
{
    UplinkRetryEntry manual[8];
    uint8_t manualCount = 0;
    bool hasPayload = false;
    UplinkRetryEntry payload; // the pending message of one payload definition

    void queueManual(uint8_t fPort, uint8_t byte) { manual[manualCount++] = fresh(fPort, byte); }
    void storePayload(uint8_t fPort, uint8_t byte) // a newer message replaces the waiting one
    {
        payload = fresh(fPort, byte);
        hasPayload = true;
    }

    bool peekManual(uint8_t &fPort)
    {
        if (!manualCount)
            return false;
        fPort = manual[0].fPort;
        return true;
    }
    bool takeManual(UplinkRetryEntry &out)
    {
        if (!manualCount)
            return false;
        out = manual[0];
        manualCount--;
        for (uint8_t i = 0; i < manualCount; i++)
            manual[i] = manual[i + 1];
        return true;
    }
    bool payloadPending(uint8_t fPort) { return hasPayload && payload.fPort == fPort; }
    bool takePayload(UplinkRetryEntry &out)
    {
        if (!hasPayload)
            return false;
        out = payload;
        hasPayload = false;
        return true;
    }
};

struct FakeNode
{
    uint32_t dutyMs;         // silence after each transmission
    uint32_t freeAtMs = 0;
    uint8_t sentBytes[16];   // first byte of every transmitted uplink
    uint32_t sentAtMs[16];
    uint8_t sentCount = 0;

    uint32_t timeUntilUplink(uint32_t now) const { return (int32_t)(freeAtMs - now) > 0 ? freeAtMs - now : 0; }
    int16_t send(const UplinkRetryEntry &e, uint32_t now)
    {
        if (timeUntilUplink(now))
            return RADIOLIB_ERR_UPLINK_UNAVAILABLE;
        sentBytes[sentCount] = e.data[0];
        sentAtMs[sentCount++] = now;
        freeAtMs = now + dutyMs;
        return RADIOLIB_ERR_NONE;
    }
};

// One round of the task's loop at `now`; returns what was picked.
template <uint8_t SLOTS>
static UplinkSource step(UplinkRetry<SLOTS> &r, Sources &q, FakeNode &node, uint32_t now)
{
    UplinkRetryEntry e;
    UplinkSource source = nextUplink(r, q, now, node.timeUntilUplink(now), e);
    if (source == UPLINK_NONE)
        return source;
    int16_t state = node.send(e, now);
    if (state >= RADIOLIB_ERR_NONE)
        r.sent(e);
    else
        r.failed(e, state, now, node.timeUntilUplink(now));
    return source;
}

// Retries off, a burst of three manual uplinks, duty-cycle wait 50 s: all three go out, 50 s
// apart. (Before, the second was attempted at once, deferred and dropped, and so was the third.)
void test_retries_off_burst_waits_for_duty_cycle()
{
    UplinkRetryConfig off = CFG;
    off.maxRetries = 0;
    UplinkRetry<4> r(off);
    Sources q;
    FakeNode node = {50000};
    q.queueManual(1, 1);
    q.queueManual(1, 2);
    q.queueManual(1, 3);
    for (uint32_t now = 0; now <= 120000; now += 1000) // the task looks once per second
        step(r, q, node, now);
    TEST_ASSERT_EQUAL(3, node.sentCount);
    TEST_ASSERT_EQUAL_UINT8(1, node.sentBytes[0]);
    TEST_ASSERT_EQUAL_UINT8(2, node.sentBytes[1]);
    TEST_ASSERT_EQUAL_UINT8(3, node.sentBytes[2]);
    TEST_ASSERT_EQUAL_UINT32(0, node.sentAtMs[0]);
    TEST_ASSERT_EQUAL_UINT32(50000, node.sentAtMs[1]);
    TEST_ASSERT_EQUAL_UINT32(100000, node.sentAtMs[2]);
    TEST_ASSERT_EQUAL(0, q.manualCount);
    TEST_ASSERT_EQUAL(0, r.stats().dropped);
    TEST_ASSERT_EQUAL(0, r.stats().queued); // waiting is not a failed attempt
}

// Retries off still means: a send that really failed is not repeated.
void test_retries_off_failed_send_is_dropped()
{
    UplinkRetryConfig off = CFG;
    off.maxRetries = 0;
    UplinkRetry<4> r(off);
    Sources q;
    UplinkRetryEntry e;
    q.queueManual(1, 1);
    TEST_ASSERT_EQUAL(UPLINK_MANUAL, nextUplink(r, q, 0, 0, e));
    TEST_ASSERT_FALSE(r.failed(e, RADIOLIB_ERR_TX_TIMEOUT, 0, 0));
    TEST_ASSERT_EQUAL(1, r.stats().dropped);
    TEST_ASSERT_EQUAL(UPLINK_NONE, nextUplink(r, q, 1000, 0, e));
}

// Nothing is taken while the duty cycle forbids an uplink: not a manual uplink, not a due
// retry (it would use up a retry), not a payload message.
void test_nothing_taken_during_duty_cycle_wait()
{
    UplinkRetry<4> r(CFG);
    Sources q;
    UplinkRetryEntry e;
    r.failed(fresh(10, 9), RADIOLIB_ERR_TX_TIMEOUT, 0, 0); // due at 30 s
    q.queueManual(1, 1);
    q.storePayload(12, 5);
    TEST_ASSERT_EQUAL(UPLINK_NONE, nextUplink(r, q, 40000, 20000, e));
    TEST_ASSERT_EQUAL(1, q.manualCount);
    TEST_ASSERT_TRUE(q.hasPayload);
    TEST_ASSERT_EQUAL(1, r.pending());
    TEST_ASSERT_EQUAL(0, r.stats().retried);
    // the wait is over: manual first, then the retry, then the payload
    TEST_ASSERT_EQUAL(UPLINK_MANUAL, nextUplink(r, q, 60000, 0, e));
    TEST_ASSERT_EQUAL_UINT8(1, e.fPort);
    TEST_ASSERT_EQUAL(UPLINK_RETRY, nextUplink(r, q, 60000, 0, e));
    TEST_ASSERT_EQUAL_UINT8(10, e.fPort);
    TEST_ASSERT_EQUAL(1, e.failures);
    TEST_ASSERT_EQUAL(UPLINK_PAYLOAD, nextUplink(r, q, 60000, 0, e));
    TEST_ASSERT_EQUAL_UINT8(12, e.fPort);
    TEST_ASSERT_EQUAL(0, e.failures);
    TEST_ASSERT_EQUAL(UPLINK_NONE, nextUplink(r, q, 60000, 0, e));
}

// A payload source faster than the duty cycle (a message every 10 s, wait 50 s): each uplink
// carries the newest message, the older ones are replaced while they wait, none goes out twice.
void test_payload_newest_wins_during_duty_cycle_wait()
{
    UplinkRetry<4> r(CFG);
    Sources q;
    FakeNode node = {50000};
    for (uint32_t now = 0; now <= 100000; now += 1000)
    {
        if (now % 10000 == 0)
            q.storePayload(12, 1 + now / 10000); // messages 1..11
        step(r, q, node, now);
    }
    TEST_ASSERT_EQUAL(3, node.sentCount);
    TEST_ASSERT_EQUAL_UINT8(1, node.sentBytes[0]);  // at 0 s
    TEST_ASSERT_EQUAL_UINT8(6, node.sentBytes[1]);  // at 50 s: the message of 50 s, not 2..5
    TEST_ASSERT_EQUAL_UINT8(11, node.sentBytes[2]); // at 100 s
    TEST_ASSERT_FALSE(q.hasPayload);
    TEST_ASSERT_EQUAL(0, r.pending());
    TEST_ASSERT_EQUAL(0, r.stats().dropped);
}

// A manual uplink stays queued while a retry waits on its fPort; other sources go on.
void test_manual_held_while_retry_waits_on_its_fport()
{
    UplinkRetry<4> r(CFG);
    Sources q;
    UplinkRetryEntry e;
    r.failed(fresh(1, 9), RADIOLIB_ERR_TX_TIMEOUT, 0, 0); // due at 30 s
    q.queueManual(1, 1);
    q.storePayload(12, 5);
    TEST_ASSERT_EQUAL(UPLINK_PAYLOAD, nextUplink(r, q, 1000, 0, e));
    TEST_ASSERT_EQUAL(UPLINK_NONE, nextUplink(r, q, 2000, 0, e));
    TEST_ASSERT_EQUAL(1, q.manualCount);
    TEST_ASSERT_EQUAL(UPLINK_RETRY, nextUplink(r, q, 30000, 0, e));
    TEST_ASSERT_EQUAL_UINT8(9, e.data[0]);
    TEST_ASSERT_EQUAL(UPLINK_MANUAL, nextUplink(r, q, 30000, 0, e));
    TEST_ASSERT_EQUAL_UINT8(1, e.data[0]);
    TEST_ASSERT_EQUAL(0, r.stats().superseded);
}

// A fresh payload message replaces the retry of an older one on its fPort, due or not.
void test_payload_replaces_retry_on_its_fport()
{
    UplinkRetry<4> r(CFG);
    Sources q;
    UplinkRetryEntry e;
    r.failed(fresh(12, 1), RADIOLIB_ERR_TX_TIMEOUT, 0, 0);
    q.storePayload(12, 2);
    TEST_ASSERT_EQUAL(UPLINK_PAYLOAD, nextUplink(r, q, 1000, 0, e)); // retry not due yet
    TEST_ASSERT_EQUAL_UINT8(2, e.data[0]);
    TEST_ASSERT_EQUAL(0, r.pending());
    r.failed(e, RADIOLIB_ERR_TX_TIMEOUT, 1000, 0);
    q.storePayload(12, 3);
    TEST_ASSERT_EQUAL(UPLINK_PAYLOAD, nextUplink(r, q, 40000, 0, e)); // retry due: discarded
    TEST_ASSERT_EQUAL_UINT8(3, e.data[0]);
    TEST_ASSERT_EQUAL(0, r.pending());
    TEST_ASSERT_EQUAL(2, r.stats().superseded);
    TEST_ASSERT_EQUAL(UPLINK_NONE, nextUplink(r, q, 40000, 0, e));
}

// A payload uplink that failed keeps its origin in the retry slot, so the task can tell the
// payload when the retry went out.
void test_source_kept_for_retry()
{
    UplinkRetry<4> r(CFG);
    Sources q;
    UplinkRetryEntry e;
    q.storePayload(12, 5);
    TEST_ASSERT_EQUAL(UPLINK_PAYLOAD, nextUplink(r, q, 0, 0, e));
    TEST_ASSERT_EQUAL(UPLINK_PAYLOAD, e.source);
    TEST_ASSERT_TRUE(r.failed(e, RADIOLIB_ERR_TX_TIMEOUT, 0, 0));
    q.queueManual(1, 1);
    TEST_ASSERT_EQUAL(UPLINK_MANUAL, nextUplink(r, q, 30000, 0, e));
    TEST_ASSERT_EQUAL(UPLINK_MANUAL, e.source);
    TEST_ASSERT_EQUAL(UPLINK_RETRY, nextUplink(r, q, 30000, 0, e));
    TEST_ASSERT_EQUAL(UPLINK_PAYLOAD, e.source);
    TEST_ASSERT_EQUAL_UINT8(12, e.fPort);
}

void test_went_out()
{
    TEST_ASSERT_TRUE(uplinkWentOut(RADIOLIB_ERR_NONE, true));
    TEST_ASSERT_TRUE(uplinkWentOut(2, true));                                 // downlink in Rx2
    TEST_ASSERT_TRUE(uplinkWentOut(RADIOLIB_ERR_NO_RX_WINDOW, true));         // error after TX
    TEST_ASSERT_FALSE(uplinkWentOut(RADIOLIB_ERR_UPLINK_UNAVAILABLE, false)); // duty cycle, rejoin
    TEST_ASSERT_FALSE(uplinkWentOut(RADIOLIB_ERR_PACKET_TOO_LONG, false));    // refused before TX
    TEST_ASSERT_FALSE(uplinkWentOut(RADIOLIB_ERR_NETWORK_NOT_JOINED, false));
    TEST_ASSERT_FALSE(uplinkWentOut(RADIOLIB_ERR_TX_TIMEOUT, true));          // TxDone missing: retried
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_classification);
    RUN_TEST(test_permanent_error_not_kept);
    RUN_TEST(test_backoff_and_max_retries);
    RUN_TEST(test_duty_cycle_wait_is_minimum);
    RUN_TEST(test_room_keeps_a_burst);
    RUN_TEST(test_remaining_ms);
    RUN_TEST(test_success_counted);
    RUN_TEST(test_max_age);
    RUN_TEST(test_newest_wins_per_fport);
    RUN_TEST(test_full_evicts_oldest);
    RUN_TEST(test_millis_wraparound);
    RUN_TEST(test_disabled);
    RUN_TEST(test_retries_off_burst_waits_for_duty_cycle);
    RUN_TEST(test_retries_off_failed_send_is_dropped);
    RUN_TEST(test_nothing_taken_during_duty_cycle_wait);
    RUN_TEST(test_payload_newest_wins_during_duty_cycle_wait);
    RUN_TEST(test_manual_held_while_retry_waits_on_its_fport);
    RUN_TEST(test_payload_replaces_retry_on_its_fport);
    RUN_TEST(test_source_kept_for_retry);
    RUN_TEST(test_went_out);
    return UNITY_END();
}
