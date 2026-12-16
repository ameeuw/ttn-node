// Host tests for "has this node been given LoRaWAN keys?" (include/lora-keys.h):
// pio test -e native
#include <unity.h>
#include <string.h>
#include "lora-keys.h"

void setUp() {}
void tearDown() {}

static const uint8_t ZERO[16] = {0};
static const uint8_t KEY_A[16] = {0x2B, 0x7E, 0x15, 0x16, 0x28, 0xAE, 0xD2, 0xA6, 0xAB, 0xF7, 0x15, 0x88, 0x09, 0xCF, 0x4F, 0x3C};
static const uint8_t LAST_BYTE[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
static const uint8_t FIRST_BYTE[16] = {0x80};
static const uint64_t EUI = 0x70B3D57ED0000001ULL;

void test_key_is_set()
{
    TEST_ASSERT_FALSE(loraKeyIsSet(ZERO));
    TEST_ASSERT_FALSE(loraKeyIsSet(nullptr));
    TEST_ASSERT_TRUE(loraKeyIsSet(KEY_A));
    TEST_ASSERT_TRUE(loraKeyIsSet(LAST_BYTE)); // one bit anywhere makes it a key
    TEST_ASSERT_TRUE(loraKeyIsSet(FIRST_BYTE));
    uint8_t ff[16];
    memset(ff, 0xFF, sizeof(ff));
    TEST_ASSERT_TRUE(loraKeyIsSet(ff));
}

// The example key file: everything zero. Nothing may be transmitted.
void test_fresh_board_has_no_keys()
{
    LoraKeys k = loraOtaaKeys(0, ZERO, false, ZERO);
    TEST_ASSERT_TRUE(k == LoraKeys::DevEui);
    TEST_ASSERT_FALSE(loraMayTransmit(k));
    TEST_ASSERT_EQUAL_STRING("devEui", loraKeysMissing(k));
}

void test_otaa_1_0()
{
    // DevEUI alone (e.g. derived from the MAC) is not enough
    TEST_ASSERT_TRUE(loraOtaaKeys(EUI, ZERO, false, ZERO) == LoraKeys::AppKey);
    // AppKey alone is not enough either
    TEST_ASSERT_TRUE(loraOtaaKeys(0, KEY_A, false, ZERO) == LoraKeys::DevEui);
    // both: ready; the NwkKey buffer is ignored without LoRaWAN 1.1
    TEST_ASSERT_TRUE(loraOtaaKeys(EUI, KEY_A, false, ZERO) == LoraKeys::Ready);
    TEST_ASSERT_TRUE(loraOtaaKeys(EUI, KEY_A, false, nullptr) == LoraKeys::Ready);
    TEST_ASSERT_TRUE(loraOtaaKeys(EUI, LAST_BYTE, false, ZERO) == LoraKeys::Ready);
    TEST_ASSERT_TRUE(loraMayTransmit(loraOtaaKeys(EUI, KEY_A, false, ZERO)));
    TEST_ASSERT_NULL(loraKeysMissing(LoraKeys::Ready));
    // smallest DevEUI that is not 0
    TEST_ASSERT_TRUE(loraOtaaKeys(1, KEY_A, false, ZERO) == LoraKeys::Ready);
}

void test_otaa_1_1_needs_both_keys()
{
    TEST_ASSERT_TRUE(loraOtaaKeys(EUI, KEY_A, true, ZERO) == LoraKeys::NwkKey);
    TEST_ASSERT_TRUE(loraOtaaKeys(EUI, KEY_A, true, nullptr) == LoraKeys::NwkKey);
    TEST_ASSERT_TRUE(loraOtaaKeys(EUI, ZERO, true, KEY_A) == LoraKeys::AppKey);
    TEST_ASSERT_TRUE(loraOtaaKeys(0, KEY_A, true, KEY_A) == LoraKeys::DevEui);
    TEST_ASSERT_TRUE(loraOtaaKeys(EUI, KEY_A, true, KEY_A) == LoraKeys::Ready);
    TEST_ASSERT_EQUAL_STRING("nwkKey", loraKeysMissing(LoraKeys::NwkKey));
    TEST_ASSERT_EQUAL_STRING("appKey", loraKeysMissing(LoraKeys::AppKey));
}

void test_abp()
{
    TEST_ASSERT_TRUE(loraAbpKeys(0, ZERO, ZERO) == LoraKeys::DevAddr); // example key file
    TEST_ASSERT_TRUE(loraAbpKeys(0, KEY_A, KEY_A) == LoraKeys::DevAddr);
    TEST_ASSERT_TRUE(loraAbpKeys(0x260B1234, ZERO, KEY_A) == LoraKeys::NwkSKey);
    TEST_ASSERT_TRUE(loraAbpKeys(0x260B1234, KEY_A, ZERO) == LoraKeys::AppSKey);
    TEST_ASSERT_TRUE(loraAbpKeys(0x260B1234, KEY_A, KEY_A) == LoraKeys::Ready);
    TEST_ASSERT_FALSE(loraMayTransmit(loraAbpKeys(0, ZERO, ZERO)));
    TEST_ASSERT_EQUAL_STRING("devAddr", loraKeysMissing(LoraKeys::DevAddr));
    TEST_ASSERT_EQUAL_STRING("nwkSKey", loraKeysMissing(LoraKeys::NwkSKey));
    TEST_ASSERT_EQUAL_STRING("appSKey", loraKeysMissing(LoraKeys::AppSKey));
}

// Only Ready allows a transmission, whatever is missing.
void test_only_ready_may_transmit()
{
    const LoraKeys all[] = {LoraKeys::Ready, LoraKeys::DevEui, LoraKeys::AppKey, LoraKeys::NwkKey,
                            LoraKeys::DevAddr, LoraKeys::NwkSKey, LoraKeys::AppSKey};
    for (LoraKeys k : all)
    {
        TEST_ASSERT_EQUAL(k == LoraKeys::Ready, loraMayTransmit(k));
        TEST_ASSERT_EQUAL(k == LoraKeys::Ready, loraKeysMissing(k) == nullptr);
    }
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_key_is_set);
    RUN_TEST(test_fresh_board_has_no_keys);
    RUN_TEST(test_otaa_1_0);
    RUN_TEST(test_otaa_1_1_needs_both_keys);
    RUN_TEST(test_abp);
    RUN_TEST(test_only_ready_may_transmit);
    return UNITY_END();
}
