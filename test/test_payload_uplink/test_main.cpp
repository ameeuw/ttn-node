// Host tests for the uplink state of a payload definition (include/payload-uplink.h):
// pio test -e native
#include <unity.h>
#include "payload-uplink.h"

void setUp() {}
void tearDown() {}

// Taking a message is not sending it: no lastUplink and no rate limit before the LoRaWAN
// task reports the transmission.
void test_taken_is_not_sent()
{
    PayloadUplinkState s;
    s.store(1000);
    TEST_ASSERT_TRUE(s.pending);
    s.take(2000);
    TEST_ASSERT_FALSE(s.pending);
    TEST_ASSERT_FALSE(s.sent);
    TEST_ASSERT_FALSE(s.rateLimited(2000, 300000));
    TEST_ASSERT_EQUAL_UINT32(0, s.nextInS(2000, 300, true));
    s.transmitted(4000); // e.g. after the Rx windows, or later as a retry
    TEST_ASSERT_TRUE(s.sent);
    TEST_ASSERT_EQUAL_UINT32(4000, s.lastUplinkMs);
    TEST_ASSERT_TRUE(s.rateLimited(5000, 300000));
    TEST_ASSERT_EQUAL_UINT32(299, s.nextInS(5000, 300, true));
    TEST_ASSERT_FALSE(s.rateLimited(304000, 300000));
}

// MQTT source, minInterval 300 s, duty-cycle wait 355 s (51 bytes at SF12). A message that
// waits for the duty cycle is not taken, so it stays pending, a newer one replaces it, and it
// goes out when the wait is over: minInterval counts from the last transmission, which is
// longer ago than 300 s by then. (Before, the deferred message counted as sent when it was
// taken, and the newer one waited another 300 s.)
void test_min_interval_counts_from_the_transmission()
{
    const uint32_t minInterval = 300000;
    PayloadUplinkState s;
    s.store(0);
    s.take(0);
    s.transmitted(3000);
    s.store(100000); // next message; the duty cycle forbids an uplink until 358 s
    TEST_ASSERT_TRUE(s.rateLimited(100000, minInterval));
    s.store(200000); // a newer one replaces it
    TEST_ASSERT_TRUE(s.pending);
    TEST_ASSERT_EQUAL_UINT32(100000, s.pendingSinceMs); // still the longest waiting
    TEST_ASSERT_EQUAL_UINT32(3000, s.lastUplinkMs);     // nothing went out meanwhile
    TEST_ASSERT_FALSE(s.rateLimited(358000, minInterval)); // duty cycle over: taken at once
    s.take(358000);
    s.transmitted(361000);
    TEST_ASSERT_EQUAL_UINT32(361000, s.lastUplinkMs);
    TEST_ASSERT_FALSE(s.pending);
}

// An attempt that failed and was dropped never counts as sent.
void test_failed_attempt_leaves_last_uplink()
{
    PayloadUplinkState s;
    s.store(0);
    s.take(0);
    s.transmitted(2000);
    s.store(400000);
    s.take(400000); // TX timeout, no retry left: transmitted() is not called
    TEST_ASSERT_EQUAL_UINT32(2000, s.lastUplinkMs);
    TEST_ASSERT_FALSE(s.rateLimited(401000, 300000));
}

// gps/interval sources encode the next message `interval` after the last one was taken, and
// not while one is waiting or being sent.
void test_interval_source()
{
    const uint32_t interval = 60000;
    PayloadUplinkState s;
    TEST_ASSERT_TRUE(s.due(0, interval)); // first one right after boot
    s.store(0);
    TEST_ASSERT_FALSE(s.due(100000, interval)); // still waiting (e.g. duty cycle)
    s.take(100000);
    TEST_ASSERT_FALSE(s.due(101000, interval)); // being sent: sent is not set yet
    s.transmitted(103000);
    TEST_ASSERT_FALSE(s.due(159999, interval));
    TEST_ASSERT_TRUE(s.due(160000, interval));
    TEST_ASSERT_EQUAL_UINT32(59, s.nextInS(101000, 60, false));
    TEST_ASSERT_EQUAL_UINT32(0, s.nextInS(160000, 60, false));
}

void test_millis_wraparound()
{
    PayloadUplinkState s;
    s.store(0xFFFFF000u);
    s.take(0xFFFFF000u);
    s.transmitted(0xFFFFF000u);
    TEST_ASSERT_TRUE(s.rateLimited(0x00000100u, 300000)); // 4.4 s later, past the wrap
    TEST_ASSERT_FALSE(s.due(0x00000100u, 60000));
    TEST_ASSERT_FALSE(s.rateLimited(0xFFFFF000u + 300000u, 300000));
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_taken_is_not_sent);
    RUN_TEST(test_min_interval_counts_from_the_transmission);
    RUN_TEST(test_failed_attempt_leaves_last_uplink);
    RUN_TEST(test_interval_source);
    RUN_TEST(test_millis_wraparound);
    return UNITY_END();
}
