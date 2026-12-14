// Host tests for the sensor detection (include/sensor-detect.h): pio test -e native
#include <unity.h>
#include <string>
#include "sensor-detect.h"

void setUp() {}
void tearDown() {}

// Messages as Tasmota publishes them.
static const char BME280[] = R"({"Time":"2026-12-14T10:15:00","BME280":{"Temperature":21.4,"Humidity":48.2,"DewPoint":10.0,"Pressure":1003.6},"PressureUnit":"hPa","TempUnit":"C"})";
static const char ENERGY[] = R"({"Time":"2026-12-14T10:15:00","ENERGY":{"TotalStartTime":"2026-01-02T09:00:00","Total":1234.567,"Yesterday":4.321,"Today":1.234,"Period":12,"Power":342,"ApparentPower":360,"ReactivePower":112,"Factor":0.95,"Voltage":231,"Current":1.558}})";
static const char STATE[] = R"({"Time":"2026-12-14T10:15:00","Uptime":"3T02:10:09","UptimeSec":267009,"Heap":25,"SleepMode":"Dynamic","Sleep":50,"LoadAvg":19,"MqttCount":1,"POWER":"ON","Wifi":{"AP":1,"SSId":"LUDWIG","BSSId":"AA:BB:CC:DD:EE:FF","Channel":6,"Mode":"11n","RSSI":62,"Signal":-69,"LinkCount":1,"Downtime":"0T00:00:03"}})";
static const char STATUS8[] = R"({"StatusSNS":{"Time":"2026-12-14T10:15:00","COUNTER":{"C1":70583},"DS18B20":{"Id":"0316A2795BFF","Temperature":-3.5},"AM2301":{"Temperature":22.9,"Humidity":41.0,"DewPoint":8.9},"ANALOG":{"A0":512},"TempUnit":"C"}})";
static const char THREE_PHASE[] = R"({"Time":"2026-12-14T10:15:00","ENERGY":{"Total":80123.4,"Power":[1210,-350,4800],"Voltage":[229,231,230],"Current":[5.31,1.62,20.94]}})";

struct Found
{
    bool ok = false;
    std::string topic, root, name, type, kind;
    int scale = 0;
    double value = 0;
};

static Found find(const SensorDetector &d, const char *path, const char *topic = nullptr)
{
    Found r;
    for (int i = 0; i < SENSOR_DETECT_SOURCES; i++)
    {
        const SensorDetector::Source *src = d.source(i);
        if (!src || (topic && strcmp(topic, src->topic) != 0))
            continue;
        SensorSuggestion s;
        for (int j = 0; j < SENSOR_DETECT_FIELDS; j++)
            if (d.suggestion(i, j, s) && strcmp(s.path, path) == 0)
            {
                r.ok = true;
                r.topic = src->topic, r.root = src->root, r.name = s.name, r.type = s.type, r.kind = s.kind;
                r.scale = s.scale, r.value = s.value;
            }
    }
    return r;
}

static int count(const SensorDetector &d)
{
    int n = 0;
    SensorSuggestion s;
    for (int i = 0; i < SENSOR_DETECT_SOURCES; i++)
        for (int j = 0; d.source(i) && j < SENSOR_DETECT_FIELDS; j++)
            n += d.suggestion(i, j, s);
    return n;
}

static void expect(const SensorDetector &d, const char *path, const char *name, const char *type, int scale, const char *kind, double value)
{
    Found f = find(d, path);
    TEST_ASSERT_TRUE_MESSAGE(f.ok, path);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(name, f.name.c_str(), path);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(type, f.type.c_str(), path);
    TEST_ASSERT_EQUAL_MESSAGE(scale, f.scale, path);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(kind, f.kind.c_str(), path);
    TEST_ASSERT_TRUE_MESSAGE(fabs(value - f.value) < 1e-9, path);
}

static bool feed(SensorDetector &d, const char *topic, const char *json, uint32_t now = 1000, SensorDetector::DefinedFn fn = nullptr)
{
    return d.feed(topic, json, strlen(json), now, fn);
}

static void test_bme280()
{
    SensorDetector d;
    TEST_ASSERT_TRUE(feed(d, "tele/bme/SENSOR", BME280, 5000));
    TEST_ASSERT_EQUAL(4, count(d));
    expect(d, "BME280.Temperature", "temperature", "i16", 10, "temperature", 21.4);
    expect(d, "BME280.Humidity", "humidity", "u16", 10, "humidity", 48.2);
    expect(d, "BME280.DewPoint", "dewPoint", "i16", 10, "temperature", 10.0);
    expect(d, "BME280.Pressure", "pressure", "u16", 10, "pressure", 1003.6);
    TEST_ASSERT_EQUAL_STRING("tele/bme/SENSOR", d.source(0)->topic);
    TEST_ASSERT_EQUAL_STRING("", d.source(0)->root);
    TEST_ASSERT_EQUAL(5000, d.source(0)->lastMs);
    TEST_ASSERT_NULL(d.source(1));
    TEST_ASSERT_FALSE(d.overflow);
}

static void test_energy()
{
    SensorDetector d;
    TEST_ASSERT_TRUE(feed(d, "tele/plug/SENSOR", ENERGY));
    TEST_ASSERT_EQUAL(10, count(d));
    expect(d, "ENERGY.Total", "energyTotal", "u32", 1000, "energy", 1234.567); // Wh
    expect(d, "ENERGY.Today", "energyToday", "u32", 1000, "energy", 1.234);
    expect(d, "ENERGY.Yesterday", "energyYesterday", "u32", 1000, "energy", 4.321);
    expect(d, "ENERGY.Power", "power", "i32", 10, "power", 342);
    expect(d, "ENERGY.ApparentPower", "apparentPower", "i32", 10, "power", 360);
    expect(d, "ENERGY.Factor", "factor", "i8", 100, "factor", 0.95);
    expect(d, "ENERGY.Voltage", "voltage", "u16", 100, "voltage", 231);
    expect(d, "ENERGY.Current", "current", "i16", 100, "current", 1.558);
    expect(d, "ENERGY.Period", "period", "u8", 1, "value", 12);
}

static void test_state_generic_values()
{
    SensorDetector d;
    TEST_ASSERT_TRUE(feed(d, "tele/plug/STATE", STATE));
    expect(d, "UptimeSec", "uptimeSec", "u32", 1, "value", 267009);
    expect(d, "Heap", "heap", "u8", 1, "value", 25);
    expect(d, "Wifi.RSSI", "rssi", "u8", 1, "value", 62);
    expect(d, "Wifi.Signal", "signal", "i16", 1, "value", -69); // room for twice the value seen
    TEST_ASSERT_FALSE(find(d, "POWER").ok); // strings are not suggested
    TEST_ASSERT_FALSE(find(d, "Time").ok);
    TEST_ASSERT_FALSE(find(d, "Wifi.SSId").ok);
}

static void test_status8_root_and_names()
{
    SensorDetector d;
    TEST_ASSERT_TRUE(feed(d, "stat/COOLBOX/STATUS8", STATUS8));
    Found f = find(d, "COUNTER.C1");
    TEST_ASSERT_TRUE(f.ok);
    TEST_ASSERT_EQUAL_STRING("StatusSNS", f.root.c_str()); // paths are relative to the root
    expect(d, "COUNTER.C1", "c1", "u32", 1, "counter", 70583);
    // two sensors with a temperature: the sensor name becomes part of the field name
    expect(d, "DS18B20.Temperature", "ds18b20Temperature", "i16", 10, "temperature", -3.5);
    expect(d, "AM2301.Temperature", "am2301Temperature", "i16", 10, "temperature", 22.9);
    expect(d, "AM2301.Humidity", "humidity", "u16", 10, "humidity", 41.0);
    expect(d, "ANALOG.A0", "a0", "u16", 1, "value", 512);
    TEST_ASSERT_FALSE(find(d, "DS18B20.Id").ok);
}

static void test_three_phase_arrays()
{
    SensorDetector d;
    TEST_ASSERT_TRUE(feed(d, "tele/meter/SENSOR", THREE_PHASE));
    expect(d, "ENERGY.Total", "energyTotal", "u32", 1000, "energy", 80123.4);
    expect(d, "ENERGY.Power.0", "power1", "i32", 10, "power", 1210);
    expect(d, "ENERGY.Power.1", "power2", "i32", 10, "power", -350);
    expect(d, "ENERGY.Power.2", "power3", "i32", 10, "power", 4800);
    expect(d, "ENERGY.Current.2", "current3", "i16", 100, "current", 20.94);
}

static void test_updates_value_and_widens_type()
{
    SensorDetector d;
    feed(d, "tele/a/SENSOR", R"({"SCD40":{"CarbonDioxide":120,"Temperature":20},"Flow":1.5})", 1000);
    expect(d, "SCD40.CarbonDioxide", "carbonDioxide", "u8", 1, "value", 120);
    expect(d, "Flow", "flow", "u8", 10, "value", 1.5);
    feed(d, "tele/a/SENSOR", R"({"SCD40":{"CarbonDioxide":1450,"Temperature":4000.5},"Flow":-2.25})", 9000);
    TEST_ASSERT_EQUAL(3, count(d));
    expect(d, "SCD40.CarbonDioxide", "carbonDioxide", "u16", 1, "value", 1450);
    expect(d, "SCD40.Temperature", "temperature", "i32", 10, "temperature", 4000.5); // does not fit i16
    expect(d, "Flow", "flow", "i16", 100, "value", -2.25);
    TEST_ASSERT_EQUAL(9000, d.source(0)->lastMs);
    // too large for any integer type
    feed(d, "tele/a/SENSOR", R"({"Flow":1e12})");
    expect(d, "Flow", "flow", "f32", 1, "value", 1e12);
}

static bool definedFn(void *, const char *topic, const char *root, const char *path)
{
    return strcmp(topic, "stat/COOLBOX/STATUS8") == 0 &&
           (sensorPathEquals("StatusSNS", "AM2301.Humidity", root, path) || sensorPathEquals("", "StatusSNS.COUNTER.C1", root, path));
}

static void test_defined_fields_are_not_suggested()
{
    SensorDetector d;
    feed(d, "stat/COOLBOX/STATUS8", STATUS8, 1000, definedFn);
    TEST_ASSERT_FALSE(find(d, "AM2301.Humidity").ok);
    TEST_ASSERT_FALSE(find(d, "COUNTER.C1").ok);
    TEST_ASSERT_TRUE(find(d, "AM2301.Temperature").ok);

    // defined later (the user added it): prune drops it, and the source with its last field
    SensorDetector e;
    feed(e, "stat/COOLBOX/STATUS8", R"({"StatusSNS":{"AM2301":{"Humidity":41.0}}})");
    feed(e, "tele/bme/SENSOR", BME280);
    TEST_ASSERT_EQUAL(5, count(e));
    e.prune(definedFn, nullptr);
    TEST_ASSERT_EQUAL(4, count(e));
    TEST_ASSERT_NULL(e.source(0));
    TEST_ASSERT_NOT_NULL(e.source(1));
}

static void test_path_equals()
{
    TEST_ASSERT_TRUE(sensorPathEquals("", "A.b", "", "A.b"));
    TEST_ASSERT_TRUE(sensorPathEquals("StatusSNS", "A.b", "StatusSNS", "A.b"));
    TEST_ASSERT_TRUE(sensorPathEquals("StatusSNS", "A.b", "", "StatusSNS.A.b"));
    TEST_ASSERT_TRUE(sensorPathEquals("", "StatusSNS.A.b", "StatusSNS", "A.b"));
    TEST_ASSERT_FALSE(sensorPathEquals("StatusSNS", "A.b", "", "A.b"));
    TEST_ASSERT_FALSE(sensorPathEquals("StatusSNS", "A.b", "StatusSTS", "A.b"));
    TEST_ASSERT_FALSE(sensorPathEquals("", "StatusSNSxA.b", "StatusSNS", "A.b"));
}

static void test_ignored_messages()
{
    SensorDetector d;
    TEST_ASSERT_FALSE(feed(d, "tele/plug/LWT", "Online"));
    TEST_ASSERT_FALSE(feed(d, "stat/plug/POWER", "ON"));
    TEST_ASSERT_FALSE(feed(d, "some/number", "42"));
    TEST_ASSERT_FALSE(feed(d, "some/array", "[1,2,3]"));
    TEST_ASSERT_FALSE(feed(d, "cmnd/plug/Backlog", R"({"Value":1})"));
    TEST_ASSERT_FALSE(feed(d, "tele/a-topic-that-is-much-too-long-to-be-remembered/SENSOR", BME280));
    TEST_ASSERT_TRUE(feed(d, "stat/plug/RESULT", R"({"POWER":"ON"})")); // valid, nothing numeric
    TEST_ASSERT_TRUE(feed(d, "x/empty", "{}"));
    TEST_ASSERT_EQUAL(0, count(d));
    TEST_ASSERT_NULL(d.source(0));
}

static void test_malformed_json()
{
    SensorDetector d;
    TEST_ASSERT_FALSE(feed(d, "t/1", R"({"A":1,"B":)"));
    TEST_ASSERT_FALSE(feed(d, "t/2", R"({"A":{"B":2})"));
    TEST_ASSERT_FALSE(feed(d, "t/3", R"({"A" 1})"));
    TEST_ASSERT_FALSE(feed(d, "t/4", R"({"A":1.2.3})"));
    TEST_ASSERT_FALSE(feed(d, "t/5", R"({"A":"unterminated)"));
    TEST_ASSERT_FALSE(feed(d, "t/6", R"({"A":[1,2})"));
    // the length counts, not a terminating 0
    TEST_ASSERT_FALSE(d.feed("t/7", R"({"A":1,"B":2})", 7, 0));
    TEST_ASSERT_TRUE(find(d, "A", "t/7").ok);
    TEST_ASSERT_FALSE(find(d, "B", "t/7").ok);
    // deeply nested input must not run away
    std::string deep;
    for (int i = 0; i < 200; i++)
        deep += R"({"a":)";
    TEST_ASSERT_FALSE(feed(d, "t/8", deep.c_str()));
}

static void test_odd_keys_and_values()
{
    SensorDetector d;
    TEST_ASSERT_TRUE(feed(d, "tele/x/SENSOR",
                          R"({"SHT3X-0x44":{"Temperature":20.1},"PM2.5":12,"esc\"aped":3,"":4,"ok":true,"none":null,
                              "Total_in":4321.9876,"1wire":7,"exp":2.5e2,"neg":-0.0,
                              "a-very-long-sensor-name-that-does-not-fit":{"Temperature":1},
                              "list":[1,2,3,4,5,6],"objs":[{"v":1}]})"));
    expect(d, "SHT3X-0x44.Temperature", "temperature", "i16", 10, "temperature", 20.1);
    TEST_ASSERT_FALSE(find(d, "PM2.5").ok);  // a dot in a key cannot be addressed by a path
    TEST_ASSERT_FALSE(find(d, "PM2").ok);
    TEST_ASSERT_FALSE(find(d, "ok").ok);
    TEST_ASSERT_FALSE(find(d, "none").ok);
    expect(d, "Total_in", "totalIn", "u32", 1000, "value", 4321.9876);
    expect(d, "1wire", "f1wire", "u8", 1, "value", 7); // names must not start with a digit
    expect(d, "exp", "exp", "u16", 1, "value", 250);
    TEST_ASSERT_TRUE(find(d, "neg").ok);
    TEST_ASSERT_FALSE(find(d, "a-very-long-sensor-name-that-does-not-fit.Temperature").ok);
    TEST_ASSERT_TRUE(find(d, "list.3").ok);
    TEST_ASSERT_FALSE(find(d, "list.4").ok); // only the first elements of an array
    expect(d, "objs.0.v", "v", "u8", 1, "value", 1);
}

static void test_names_are_valid_and_unique()
{
    SensorDetector d;
    feed(d, "tele/x/SENSOR", R"({"DS18B20-1":{"Temperature":1},"DS18B20_1":{"Temperature":2},
        "AVeryLongSensorNameA":{"Temperature12345":3},"AVeryLongSensorNameB":{"Temperature12345":3},
        "A":{"Temperature":4}})");
    std::string names[SENSOR_DETECT_FIELDS];
    int n = 0;
    SensorSuggestion s;
    for (int j = 0; j < SENSOR_DETECT_FIELDS; j++)
        if (d.suggestion(0, j, s))
        {
            TEST_ASSERT_TRUE(strlen(s.name) >= 1 && strlen(s.name) <= 24);
            TEST_ASSERT_TRUE(isalpha((unsigned char)s.name[0]));
            for (const char *c = s.name; *c; c++)
                TEST_ASSERT_TRUE(isalnum((unsigned char)*c));
            for (int k = 0; k < n; k++)
                TEST_ASSERT_TRUE_MESSAGE(names[k] != s.name, s.name);
            names[n++] = s.name;
        }
    TEST_ASSERT_EQUAL(5, n);
    TEST_ASSERT_EQUAL_STRING("aTemperature", find(d, "A.Temperature").name.c_str());
}

static void test_bounded()
{
    TEST_ASSERT_LESS_OR_EQUAL(3400, sizeof(SensorDetector));

    // more topics than sources
    SensorDetector d;
    char topic[32];
    for (int i = 0; i < SENSOR_DETECT_SOURCES + 3; i++)
    {
        snprintf(topic, sizeof(topic), "tele/dev%d/SENSOR", i);
        feed(d, topic, R"({"Value":1})");
    }
    TEST_ASSERT_TRUE(d.overflow);
    TEST_ASSERT_EQUAL(SENSOR_DETECT_SOURCES, count(d));

    // more values than candidates: known quantities replace unknown ones
    SensorDetector e;
    std::string json = "{";
    for (int i = 0; i < SENSOR_DETECT_FIELDS + 10; i++)
        json += "\"v" + std::to_string(i) + "\":" + std::to_string(i) + ",";
    json += R"("BME280":{"Temperature":21.4,"Humidity":48.2}})";
    TEST_ASSERT_TRUE(feed(e, "tele/big/SENSOR", json.c_str()));
    TEST_ASSERT_TRUE(e.overflow);
    TEST_ASSERT_EQUAL(SENSOR_DETECT_FIELDS, count(e));
    TEST_ASSERT_TRUE(find(e, "BME280.Temperature").ok);
    TEST_ASSERT_TRUE(find(e, "BME280.Humidity").ok);
    TEST_ASSERT_FALSE(find(e, "v45").ok);
    // the same message again changes nothing
    TEST_ASSERT_TRUE(feed(e, "tele/big/SENSOR", json.c_str()));
    TEST_ASSERT_EQUAL(SENSOR_DETECT_FIELDS, count(e));
    TEST_ASSERT_TRUE(find(e, "BME280.Temperature").ok);

    e.clear();
    TEST_ASSERT_EQUAL(0, count(e));
    TEST_ASSERT_FALSE(e.overflow);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_bme280);
    RUN_TEST(test_energy);
    RUN_TEST(test_state_generic_values);
    RUN_TEST(test_status8_root_and_names);
    RUN_TEST(test_three_phase_arrays);
    RUN_TEST(test_updates_value_and_widens_type);
    RUN_TEST(test_defined_fields_are_not_suggested);
    RUN_TEST(test_path_equals);
    RUN_TEST(test_ignored_messages);
    RUN_TEST(test_malformed_json);
    RUN_TEST(test_odd_keys_and_values);
    RUN_TEST(test_names_are_valid_and_unique);
    RUN_TEST(test_bounded);
    return UNITY_END();
}
