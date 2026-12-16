// Host tests for the "what happens after the reboot" text (include/reboot-plan.h):
// pio test -e native
#include <unity.h>
#include <string>
#include "reboot-plan.h"

void setUp() {}
void tearDown() {}

static bool has(const std::vector<std::string> &lines, const char *text)
{
    for (const std::string &l : lines)
        if (l.find(text) != std::string::npos)
            return true;
    return false;
}

// A fresh board: the phone is on the open access point, a home network was just saved.
static RebootPlanInput setup()
{
    RebootPlanInput in;
    in.viaAp = true;
    in.apSsid = "LUDWIG";
    in.apSsidNow = "LUDWIG";
    in.staSsid = "home";
    in.hostname = "ttgo-tbeam";
    in.apIp = "192.168.4.1";
    in.display = true;
    return in;
}

void test_setup_through_the_access_point()
{
    std::vector<std::string> p = rebootPlan(setup());
    TEST_ASSERT_EQUAL(4, p.size());
    TEST_ASSERT_TRUE(has(p, "joins the WiFi network 'home'"));
    TEST_ASSERT_TRUE(has(p, "access point 'LUDWIG' drops")); // the user must know the page will be gone
    TEST_ASSERT_TRUE(has(p, "Connect to 'home' and open http://ttgo-tbeam.local/"));
    TEST_ASSERT_TRUE(has(p, "shown on the board's display"));
    TEST_ASSERT_TRUE(has(p, "access point 'LUDWIG' and open http://192.168.4.1/")); // way back after a typo
    TEST_ASSERT_FALSE(has(p, "is called"));
}

void test_no_display_points_to_the_router()
{
    RebootPlanInput in = setup();
    in.display = false;
    std::vector<std::string> p = rebootPlan(in);
    TEST_ASSERT_FALSE(has(p, "display"));
    TEST_ASSERT_TRUE(has(p, "device list of your router"));
}

// On the station network nothing drops for the user: no access point warning.
void test_from_the_station_network()
{
    RebootPlanInput in = setup();
    in.viaAp = false;
    std::vector<std::string> p = rebootPlan(in);
    TEST_ASSERT_EQUAL(3, p.size());
    TEST_ASSERT_FALSE(has(p, "drops"));
    TEST_ASSERT_TRUE(has(p, "Afterwards the board is at http://ttgo-tbeam.local/"));
    TEST_ASSERT_TRUE(has(p, "the access point stays on"));
}

void test_access_point_renamed()
{
    RebootPlanInput in = setup();
    in.apSsid = "garden-node";
    std::vector<std::string> p = rebootPlan(in);
    TEST_ASSERT_TRUE(has(p, "access point 'LUDWIG' drops")); // the name the user is connected to now
    TEST_ASSERT_TRUE(has(p, "After the restart it is called 'garden-node'."));
    TEST_ASSERT_TRUE(has(p, "access point 'garden-node' and open")); // the fallback uses the new name
    in.apSsidNow = ""; // unknown: no rename claimed
    TEST_ASSERT_FALSE(has(rebootPlan(in), "is called"));
}

void test_access_point_only()
{
    RebootPlanInput in = setup();
    in.staSsid = "";
    std::vector<std::string> p = rebootPlan(in);
    TEST_ASSERT_EQUAL(2, p.size());
    TEST_ASSERT_TRUE(has(p, "own access point 'LUDWIG' only"));
    TEST_ASSERT_TRUE(has(p, "connect to 'LUDWIG' again and open http://192.168.4.1/"));
    TEST_ASSERT_FALSE(has(p, ".local"));

    in.apSsid = "garden-node";
    p = rebootPlan(in);
    TEST_ASSERT_TRUE(has(p, "access point 'LUDWIG' is gone"));
    TEST_ASSERT_TRUE(has(p, "it is called 'garden-node'"));
    TEST_ASSERT_TRUE(has(p, "connect to 'garden-node' again"));

    in.viaAp = false; // station removed while on the station network: the board leaves it
    p = rebootPlan(in);
    TEST_ASSERT_EQUAL(2, p.size());
    TEST_ASSERT_TRUE(has(p, "only be reached through that access point, at http://192.168.4.1/"));
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_setup_through_the_access_point);
    RUN_TEST(test_no_display_points_to_the_router);
    RUN_TEST(test_from_the_station_network);
    RUN_TEST(test_access_point_renamed);
    RUN_TEST(test_access_point_only);
    return UNITY_END();
}
