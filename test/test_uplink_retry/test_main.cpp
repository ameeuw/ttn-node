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
    return UNITY_END();
}
