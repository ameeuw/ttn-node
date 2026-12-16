// Host tests for complete-or-failed JSON output (include/json-checked.h): pio test -e native
#include <unity.h>
#include <string>
#include <string.h>
#include "json-checked.h"

void setUp() {}
void tearDown() {}

// Behaves like an Arduino String on a full heap: it takes what fits and silently drops the rest,
// while every write still reports success (worst case: the caller sees no error at all).
struct StuckString
{
    std::string text;
    size_t limit;
    explicit StuckString(size_t l) : limit(l) {}
    size_t write(uint8_t c) { return write(&c, 1); }
    size_t write(const uint8_t *s, size_t n)
    {
        size_t take = text.size() + n <= limit ? n : limit - text.size();
        text.append((const char *)s, take);
        return n;
    }
    size_t length() const { return text.size(); }
};

static void fillDefinition(JsonDocument &doc, const char *id, int fields)
{
    doc.clear();
    doc["id"] = id;
    doc["fPort"] = 10;
    JsonArray f = doc.createNestedArray("fields");
    for (int i = 0; i < fields; i++)
    {
        JsonObject o = f.createNestedObject();
        o["name"] = "value";
        o["path"] = "StatusSNS.ENERGY.Power";
        o["type"] = "u16";
    }
}

void test_string_complete()
{
    StaticJsonDocument<256> doc;
    doc["a"] = 1;
    doc["b"] = "text";
    std::string out;
    TEST_ASSERT_TRUE(jsonToString(doc, out));
    TEST_ASSERT_EQUAL_STRING("{\"a\":1,\"b\":\"text\"}", out.c_str());
}

// The bug: the text is cut off, serializeJson() does not say so.
void test_string_that_stops_growing_is_reported()
{
    DynamicJsonDocument doc(4096);
    fillDefinition(doc, "power", 20);
    size_t need = measureJson(doc);
    TEST_ASSERT_GREATER_THAN(1000, need);

    StuckString cut(need - 1); // one byte short: even the smallest loss counts
    TEST_ASSERT_EQUAL(need, serializeJson(doc, cut)); // "success" by the return value
    cut.text.clear();
    TEST_ASSERT_FALSE(jsonToString(doc, cut));

    StuckString third(need / 3);
    TEST_ASSERT_FALSE(jsonToString(doc, third));
    StuckString enough(need);
    TEST_ASSERT_TRUE(jsonToString(doc, enough));
    TEST_ASSERT_EQUAL(need, enough.length());
}

void test_string_appends_to_existing_text()
{
    StaticJsonDocument<64> doc;
    doc["a"] = 1;
    std::string out = "x=";
    TEST_ASSERT_TRUE(jsonToString(doc, out));
    TEST_ASSERT_EQUAL_STRING("x={\"a\":1}", out.c_str());
}

void test_list_equals_one_document()
{
    // the same three definitions as one array document and through the list writer
    DynamicJsonDocument all(8192), one(4096);
    JsonArray arr = all.to<JsonArray>();
    char buf[4096];
    JsonListWriter list(buf, sizeof(buf));
    const char *ids[] = {"gps", "power", "co2"};
    for (int i = 0; i < 3; i++)
    {
        fillDefinition(one, ids[i], i + 1);
        arr.add(one);
        TEST_ASSERT_TRUE(list.add(one));
    }
    TEST_ASSERT_FALSE(list.complete()); // not closed yet
    TEST_ASSERT_TRUE(list.finish());
    std::string expected;
    serializeJson(all, expected);
    TEST_ASSERT_EQUAL_STRING(expected.c_str(), buf);
    TEST_ASSERT_EQUAL(expected.size(), list.length());
    TEST_ASSERT_EQUAL(expected.size(), list.needed());
    TEST_ASSERT_EQUAL(expected.size(), strlen(buf));
}

void test_empty_list()
{
    char buf[3];
    JsonListWriter list(buf, sizeof(buf));
    TEST_ASSERT_TRUE(list.finish());
    TEST_ASSERT_EQUAL_STRING("[]", buf);
    TEST_ASSERT_EQUAL(2, list.needed());

    char tooSmall[2];
    JsonListWriter small(tooSmall, sizeof(tooSmall));
    TEST_ASSERT_FALSE(small.finish());
    TEST_ASSERT_EQUAL(2, small.needed());
    TEST_ASSERT_EQUAL(0, small.length());
}

void test_measure_only_then_exact_buffer()
{
    DynamicJsonDocument one(4096);
    JsonListWriter measure(nullptr, 0);
    for (int i = 0; i < 4; i++)
    {
        fillDefinition(one, "payload", 5);
        TEST_ASSERT_FALSE(measure.add(one)); // nothing is written
    }
    TEST_ASSERT_FALSE(measure.finish());
    size_t need = measure.needed();
    TEST_ASSERT_EQUAL(0, measure.length());

    char buf[2048];
    TEST_ASSERT_LESS_THAN(sizeof(buf) - 8, need);
    memset(buf, 0x55, sizeof(buf));
    JsonListWriter exact(buf, need + 1); // text + terminating 0
    for (int i = 0; i < 4; i++)
    {
        fillDefinition(one, "payload", 5);
        TEST_ASSERT_TRUE(exact.add(one));
    }
    TEST_ASSERT_TRUE(exact.finish());
    TEST_ASSERT_EQUAL(need, strlen(buf));
    TEST_ASSERT_EQUAL(need, exact.length());
    TEST_ASSERT_EQUAL_HEX8(0x55, buf[need + 1]); // nothing beyond the buffer
    DynamicJsonDocument check(8192);
    TEST_ASSERT_TRUE(deserializeJson(check, (const char *)buf) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL(4, check.as<JsonArray>().size());
}

// One byte too small is a failure, the size needed is still reported, and nothing is written
// outside the buffer. Checked for every size from 0 to the exact one.
void test_too_small_buffer_fails_and_reports_the_size()
{
    DynamicJsonDocument one(4096);
    JsonListWriter measure(nullptr, 0);
    for (int i = 0; i < 3; i++)
    {
        fillDefinition(one, "payload", 2);
        measure.add(one);
    }
    measure.finish();
    const size_t need = measure.needed();

    static char buf[1024];
    TEST_ASSERT_LESS_THAN(sizeof(buf) - 8, need);
    for (size_t cap = 0; cap <= need + 1; cap++)
    {
        memset(buf, 0x55, sizeof(buf));
        JsonListWriter list(buf, cap);
        bool allAdded = true;
        for (int i = 0; i < 3; i++)
        {
            fillDefinition(one, "payload", 2);
            allAdded &= list.add(one);
        }
        bool done = list.finish();
        TEST_ASSERT_EQUAL(need, list.needed());
        TEST_ASSERT_EQUAL(cap == need + 1, done);
        TEST_ASSERT_EQUAL(cap == need + 1, list.complete());
        if (cap <= need)
        {
            TEST_ASSERT_EQUAL(0, list.length());
            if (cap)
                TEST_ASSERT_EQUAL(0, strlen(buf)); // no fragment that looks like a text
        }
        else
            TEST_ASSERT_TRUE(allAdded);
        for (size_t i = cap; i < cap + 8; i++)
            TEST_ASSERT_EQUAL_HEX8(0x55, buf[i]);
    }
}

void test_nothing_is_accepted_after_a_failure()
{
    StaticJsonDocument<128> big, small;
    big["text"] = "0123456789012345678901234567890123456789";
    small["a"] = 1;
    char buf[24];
    JsonListWriter list(buf, sizeof(buf));
    TEST_ASSERT_FALSE(list.add(big));
    TEST_ASSERT_FALSE(list.add(small)); // would fit, but the list is already broken
    TEST_ASSERT_FALSE(list.finish());
    TEST_ASSERT_EQUAL(1 + measureJson(big) + 1 + measureJson(small) + 1, list.needed());
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_string_complete);
    RUN_TEST(test_string_that_stops_growing_is_reported);
    RUN_TEST(test_string_appends_to_existing_text);
    RUN_TEST(test_list_equals_one_document);
    RUN_TEST(test_empty_list);
    RUN_TEST(test_measure_only_then_exact_buffer);
    RUN_TEST(test_too_small_buffer_fails_and_reports_the_size);
    RUN_TEST(test_nothing_is_accepted_after_a_failure);
    return UNITY_END();
}
