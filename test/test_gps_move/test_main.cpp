// Native unit tests for the GPS minimum-distance rule: pio test -e native
#include <unity.h>
#include "gps-move.h"

void setUp() {}
void tearDown() {}

static void test_distance()
{
    TEST_ASSERT_EQUAL_FLOAT(0, gpsDistanceM(52.5, 13.4, 52.5, 13.4));
    // 0.001 deg latitude = 111.2 m
    TEST_ASSERT_FLOAT_WITHIN(0.5, 111.2, gpsDistanceM(52.0, 8.0, 52.001, 8.0));
    // 0.001 deg longitude at 52 deg N = 68.5 m
    TEST_ASSERT_FLOAT_WITHIN(0.5, 68.5, gpsDistanceM(52.0, 8.0, 52.0, 8.001));
    // Berlin - Bielefeld ~ 336 km (symmetric)
    float d = gpsDistanceM(52.51704, 13.38886, 52.01910, 8.53100);
    TEST_ASSERT_FLOAT_WITHIN(2000, 336000, d);
    TEST_ASSERT_EQUAL_FLOAT(d, gpsDistanceM(52.01910, 8.53100, 52.51704, 13.38886));
    // across the antimeridian: 0.002 deg at the equator, not ~40000 km
    TEST_ASSERT_FLOAT_WITHIN(1, 222.4, gpsDistanceM(0, 179.999, 0, -179.999));
}

static void test_off_is_every_interval()
{
    TEST_ASSERT_EQUAL(GPS_UPLINK_ALWAYS, gpsUplinkDecision(0, 3600, false, NAN, NAN, 0));
    TEST_ASSERT_EQUAL(GPS_UPLINK_ALWAYS, gpsUplinkDecision(0, 3600, true, 0, 1.0f, 60));
}

static void test_first_fix()
{
    TEST_ASSERT_EQUAL(GPS_UPLINK_FIRST, gpsUplinkDecision(100, 3600, false, NAN, 1.0f, UINT32_MAX));
    TEST_ASSERT_EQUAL(GPS_UPLINK_FIRST, gpsUplinkDecision(100, 0, false, NAN, 20.0f, UINT32_MAX)); // even a poor fix
}

static void test_moved()
{
    TEST_ASSERT_EQUAL(GPS_UPLINK_SKIP, gpsUplinkDecision(100, 3600, true, 99.9f, 1.0f, 60));
    TEST_ASSERT_EQUAL(GPS_UPLINK_MOVED, gpsUplinkDecision(100, 3600, true, 100, 1.0f, 60));
    TEST_ASSERT_EQUAL(GPS_UPLINK_MOVED, gpsUplinkDecision(100, 0, true, 5000, NAN, 60)); // HDOP unknown
}

static void test_jitter()
{
    // a jump with a poor fix does not count as movement ...
    TEST_ASSERT_EQUAL(GPS_UPLINK_SKIP, gpsUplinkDecision(100, 3600, true, 250, GPS_MOVE_MAX_HDOP + 0.1f, 60));
    TEST_ASSERT_EQUAL(GPS_UPLINK_MOVED, gpsUplinkDecision(100, 3600, true, 250, GPS_MOVE_MAX_HDOP, 60));
    // ... but the heartbeat still sends it
    TEST_ASSERT_EQUAL(GPS_UPLINK_HEARTBEAT, gpsUplinkDecision(100, 3600, true, 250, 9.9f, 3600));
}

static void test_heartbeat()
{
    TEST_ASSERT_EQUAL(GPS_UPLINK_SKIP, gpsUplinkDecision(100, 3600, true, 3, 1.0f, 3599));
    TEST_ASSERT_EQUAL(GPS_UPLINK_HEARTBEAT, gpsUplinkDecision(100, 3600, true, 3, 1.0f, 3600));
    TEST_ASSERT_EQUAL(GPS_UPLINK_SKIP, gpsUplinkDecision(100, 0, true, 3, 1.0f, 1000000)); // 0 = never
    TEST_ASSERT_EQUAL(GPS_UPLINK_MOVED, gpsUplinkDecision(100, 3600, true, 150, 1.0f, 7200)); // moved wins
}

int main(int, char **)
{
    UNITY_BEGIN();
    RUN_TEST(test_distance);
    RUN_TEST(test_off_is_every_interval);
    RUN_TEST(test_first_fix);
    RUN_TEST(test_moved);
    RUN_TEST(test_jitter);
    RUN_TEST(test_heartbeat);
    return UNITY_END();
}
