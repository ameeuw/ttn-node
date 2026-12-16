#include "payloads.h"
#include "payload-uplink.h"
#include "default-payloads.h"
#include "config.h"
#include "status.h"
#include "sensor-detect.h"
#include "json-checked.h"
#include <Preferences.h>
#include <nvs.h>
#include <esp_heap_caps.h>
#include <memory>
#include <new>

// ---------------------------------------------------------------------------
// Model
// ---------------------------------------------------------------------------
struct TypeInfo
{
    const char *name;
    uint8_t size;
    bool isSigned;
    bool isInt;
};
static const TypeInfo TYPES[] = {
    {"u8", 1, false, true}, {"i8", 1, true, true}, {"u16", 2, false, true}, {"i16", 2, true, true},
    {"u32", 4, false, true}, {"i32", 4, true, true}, {"f32", 4, false, false}, {"f64", 8, false, false}};
static const size_t TYPE_COUNT = sizeof(TYPES) / sizeof(TYPES[0]);

enum SourceType : uint8_t
{
    SRC_MQTT,
    SRC_GPS,
    SRC_INTERVAL
};
static const char *const SOURCE_NAMES[] = {"mqtt", "gps", "interval"};

struct Field
{
    String name;
    String path;
    uint8_t type; // index into TYPES
    double scale;
    double offset;
};

struct Def
{
    String id;
    String name;
    uint8_t fPort;
    bool enabled;
    uint8_t source;
    String topic;       // mqtt
    String root;        // mqtt
    uint32_t intervalS; // gps/interval: interval, mqtt: minInterval
    std::vector<Field> fields;
    uint16_t size;
};

struct Runtime
{
    uint16_t counter = 0;
    PayloadUplinkState up;     // pending / taken / transmitted (payload-uplink.h)
    time_t lastUplinkTime = 0; // of up.lastUplinkMs
    uint8_t data[PAYLOAD_MAX_BYTES];
    uint8_t length = 0;
    uint32_t lastInputMs = 0;
    String lastTopic;
    String lastInput; // last MQTT message (for the web UI)
    String note;      // why nothing is sent / last problem
    // gps source, minimum distance (gps-move.h): position in the pending message, in the one
    // the LoRaWAN task took, and in the last one that went on air (since boot)
    bool posPending = false;
    double pendingLat = 0, pendingLng = 0;
    bool posTaken = false;
    double takenLat = 0, takenLng = 0;
    bool posSent = false;
    double sentLat = 0, sentLng = 0;
};

struct Payload
{
    Def def;
    Runtime rt;
};

static std::vector<Payload> payloads;
static bool usingDefaults = true;
static uint32_t generation = 0; // bumped whenever `payloads` is replaced
static SemaphoreHandle_t lock = xSemaphoreCreateMutex();

// Sensor detection (sensor-detect.h): allocated by the first request for suggestions,
// freed SUGGESTIONS_TIMEOUT_S after the last one. Guarded by `lock`.
static SensorDetector *detector = nullptr;
static uint32_t detectorAskedMs = 0;

struct Context
{
    uint32_t time;
    uint16_t counter;
    uint32_t uptime;
};

// ---------------------------------------------------------------------------
// Parsing and validation (same rules and messages as payload-formatters/src/codec.js)
// ---------------------------------------------------------------------------
static bool validId(const String &s)
{
    if (s.length() < 1 || s.length() > 16)
        return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    return true;
}

static bool validFieldName(const String &s)
{
    if (s.length() < 1 || s.length() > 24 || isdigit((unsigned char)s[0]))
        return false;
    for (char c : s)
        if (!(isalnum((unsigned char)c) || c == '_'))
            return false;
    return true;
}

static int typeIndex(const char *name)
{
    for (size_t i = 0; i < TYPE_COUNT; i++)
        if (strcmp(TYPES[i].name, name) == 0)
            return i;
    return -1;
}

static bool fail(String &error, const String &message)
{
    error = message;
    return false;
}

static bool parseDef(JsonObjectConst o, Def &d, String &error, String where)
{
    if (o.isNull())
        return fail(error, where + ": expected an object");
    d.id = o["id"] | "";
    if (!validId(d.id))
        return fail(error, where + ".id: 1-16 characters a-z 0-9 _ -");
    where = "payload '" + d.id + "'";

    JsonVariantConst name = o["name"];
    if (!name.isNull() && (!name.is<const char *>() || strlen(name.as<const char *>()) > 32))
        return fail(error, where + ": name max 32 characters");
    d.name = name | "";

    JsonVariantConst port = o["fPort"];
    if (!port.is<int>() || port.as<int>() < 1 || port.as<int>() > 223)
        return fail(error, where + ": fPort 1-223");
    d.fPort = port.as<int>();
    d.enabled = o["enabled"] | true;

    JsonObjectConst s = o["source"];
    const char *type = s["type"] | "";
    d.source = 255;
    for (uint8_t i = 0; i < 3; i++)
        if (strcmp(type, SOURCE_NAMES[i]) == 0)
            d.source = i;
    if (d.source == 255)
        return fail(error, where + ": source.type one of mqtt, gps, interval");
    if (d.source == SRC_MQTT)
    {
        d.topic = s["topic"] | "";
        if (d.topic.length() < 1 || d.topic.length() > 64)
            return fail(error, where + ": source.topic 1-64 characters");
        JsonVariantConst root = s["root"];
        if (!root.isNull() && (!root.is<const char *>() || strlen(root.as<const char *>()) > 32))
            return fail(error, where + ": source.root max 32 characters");
        d.root = root | "";
        JsonVariantConst mi = s["minInterval"];
        if (!mi.isNull() && (!mi.is<long>() || mi.as<long>() < 0 || mi.as<long>() > 86400))
            return fail(error, where + ": source.minInterval 0-86400 s");
        d.intervalS = mi | 0;
    }
    else
    {
        JsonVariantConst iv = s["interval"];
        if (!iv.is<long>() || iv.as<long>() < 30 || iv.as<long>() > 86400)
            return fail(error, where + ": source.interval 30-86400 s");
        d.intervalS = iv.as<long>();
    }

    JsonArrayConst fields = o["fields"];
    if (fields.isNull() || fields.size() < 1 || fields.size() > PAYLOAD_MAX_FIELDS)
        return fail(error, where + ": 1-" + String(PAYLOAD_MAX_FIELDS) + " fields");
    d.fields.clear();
    d.size = 0;
    size_t i = 0;
    for (JsonObjectConst f : fields)
    {
        String fw = where + " field " + String(++i);
        Field field;
        field.name = f["name"] | "";
        if (!validFieldName(field.name))
            return fail(error, fw + ": name 1-24 characters, letters/digits/_ (not starting with a digit)");
        for (const Field &other : d.fields)
            if (other.name == field.name)
                return fail(error, fw + ": duplicate name '" + field.name + "'");
        fw += " (" + field.name + ")";
        field.path = f["path"] | "";
        if (field.path.length() < 1 || field.path.length() > 64)
            return fail(error, fw + ": path 1-64 characters");
        if (field.path[0] == '$' && field.path != "$time" && field.path != "$counter" && field.path != "$uptime")
            return fail(error, fw + ": unknown path " + field.path + " ($time, $counter, $uptime)");
        int t = typeIndex(f["type"] | "");
        if (t < 0)
            return fail(error, fw + ": type one of u8 i8 u16 i16 u32 i32 f32 f64");
        field.type = t;
        JsonVariantConst scale = f["scale"], offset = f["offset"];
        if (!scale.isNull() && (!scale.is<double>() || !isfinite(scale.as<double>()) || scale.as<double>() == 0))
            return fail(error, fw + ": scale must be a non-zero number");
        if (!offset.isNull() && (!offset.is<double>() || !isfinite(offset.as<double>())))
            return fail(error, fw + ": offset must be a number");
        field.scale = scale | 1.0;
        field.offset = offset | 0.0;
        d.size += TYPES[t].size;
        d.fields.push_back(field);
    }
    size_t maxBytes = loraMaxPayloadBytes();
    if (d.size > maxBytes)
        return fail(error, where + ": " + String(d.size) + " bytes, max " + String(maxBytes) +
                               (nodeConfig.singleChannel ? " on a single-channel network" : ""));
    return true;
}

static bool parseAll(JsonArrayConst arr, std::vector<Def> &out, String &error)
{
    if (arr.isNull())
        return fail(error, "payloads must be an array");
    if (arr.size() > PAYLOADS_MAX)
        return fail(error, "max " + String(PAYLOADS_MAX) + " payloads");
    out.clear();
    size_t i = 0;
    for (JsonObjectConst o : arr)
    {
        Def d;
        if (!parseDef(o, d, error, "payload " + String(++i)))
            return false;
        for (const Def &other : out)
        {
            if (other.id == d.id)
                return fail(error, "duplicate id '" + d.id + "'");
            if (other.fPort == d.fPort)
                return fail(error, "fPort " + String(d.fPort) + " used by '" + other.id + "' and '" + d.id + "'");
        }
        out.push_back(d);
    }
    return true;
}

static void defToJson(const Def &d, JsonObject o)
{
    o["id"] = d.id;
    if (d.name.length())
        o["name"] = d.name;
    o["fPort"] = d.fPort;
    o["enabled"] = d.enabled;
    JsonObject s = o.createNestedObject("source");
    s["type"] = SOURCE_NAMES[d.source];
    if (d.source == SRC_MQTT)
    {
        s["topic"] = d.topic;
        if (d.root.length())
            s["root"] = d.root;
        s["minInterval"] = d.intervalS;
    }
    else
        s["interval"] = d.intervalS;
    JsonArray fields = o.createNestedArray("fields");
    for (const Field &f : d.fields)
    {
        JsonObject j = fields.createNestedObject();
        j["name"] = f.name;
        j["path"] = f.path;
        j["type"] = TYPES[f.type].name;
        if (f.scale != 1)
            j["scale"] = f.scale;
        if (f.offset != 0)
            j["offset"] = f.offset;
    }
}

// ---------------------------------------------------------------------------
// Encoding
// ---------------------------------------------------------------------------

// Value at a dotted path ("TRACER.batteryVoltage", "rails.0.voltageMv"); null if absent.
static JsonVariantConst resolvePath(JsonVariantConst v, const String &path)
{
    int start = 0;
    while (true)
    {
        int dot = path.indexOf('.', start);
        String token = path.substring(start, dot < 0 ? path.length() : dot);
        if (v.is<JsonObjectConst>())
            v = v[token];
        else if (v.is<JsonArrayConst>())
        {
            for (char c : token)
                if (!isdigit((unsigned char)c))
                    return JsonVariantConst();
            v = v[(size_t)token.toInt()];
        }
        else
            return JsonVariantConst();
        if (dot < 0)
            return v;
        start = dot + 1;
    }
}

static double toNumber(JsonVariantConst v)
{
    if (v.is<bool>())
        return v.as<bool>() ? 1 : 0;
    if (v.is<double>())
        return v.as<double>();
    if (v.is<const char *>()) // Tasmota sometimes sends numbers as strings
    {
        const char *s = v.as<const char *>();
        char *end;
        double d = strtod(s, &end);
        while (isspace((unsigned char)*end))
            end++;
        if (end == s || *end || !isfinite(d))
            return NAN;
        return d;
    }
    return NAN;
}

// The object the paths of an MQTT payload refer to (`root`, e.g. Tasmota's StatusSNS).
static JsonVariantConst applyRoot(const Def &d, JsonVariantConst input)
{
    if (d.source == SRC_MQTT && d.root.length() && input[d.root].is<JsonObjectConst>())
        return input[d.root];
    return input;
}

// Packs `input` into `out` (at least d.size bytes). `values` (optional) receives the
// values as read, null = no value.
static size_t encode(const Def &d, JsonVariantConst input, const Context &ctx, uint8_t *out, JsonObject values)
{
    size_t pos = 0;
    for (const Field &f : d.fields)
    {
        double v;
        if (f.path == "$time")
            v = ctx.time;
        else if (f.path == "$counter")
            v = ctx.counter;
        else if (f.path == "$uptime")
            v = ctx.uptime;
        else
            v = toNumber(resolvePath(input, f.path));
        if (!values.isNull())
        {
            if (isnan(v))
                values[f.name] = nullptr;
            else
                values[f.name] = v;
        }

        const TypeInfo &t = TYPES[f.type];
        if (t.isInt)
        {
            int bits = t.size * 8;
            double min = t.isSigned ? -ldexp(1, bits - 1) : 0;
            double max = t.isSigned ? ldexp(1, bits - 1) - 1 : ldexp(1, bits) - 1; // max = no value
            double w;
            if (isnan(v))
                w = max;
            else
            {
                // Halves away from zero, after rounding to 12 significant digits (as the JS codec
                // does): JSON parsers may differ in the last bit, e.g. -1.255 * 100.
                char buf[32];
                snprintf(buf, sizeof(buf), "%.12g", (v - f.offset) * f.scale);
                w = round(strtod(buf, nullptr));
                if (w < min)
                    w = min;
                if (w > max - 1)
                    w = max - 1;
            }
            uint64_t u = (uint64_t)(int64_t)w;
            for (uint8_t i = 0; i < t.size; i++, u >>= 8)
                out[pos + i] = u & 0xff;
        }
        else if (t.size == 4)
        {
            float x = isnan(v) ? NAN : (float)((v - f.offset) * f.scale);
            memcpy(out + pos, &x, 4); // ESP32 is little endian
        }
        else
        {
            double x = isnan(v) ? NAN : (v - f.offset) * f.scale;
            memcpy(out + pos, &x, 8);
        }
        pos += t.size;
    }
    return pos;
}

// Status document for gps/interval sources: {gps, power, system, lora}. Built like the API
// output and parsed again, because some numbers are stored pre-formatted (serialized()).
static bool buildStatusDoc(DynamicJsonDocument &out)
{
    String text;
    {
        DynamicJsonDocument doc(8192);
        JsonObject o = doc.to<JsonObject>();
        gpsStatusJson(o);
        powerStatusJson(o);
        systemStatusJson(o.createNestedObject("system"));
        loraStatusJson(o.createNestedObject("lora"));
        serializeJson(doc, text);
    }
    return deserializeJson(out, text) == DeserializationError::Ok;
}

// ---------------------------------------------------------------------------
// Load, save, apply
// ---------------------------------------------------------------------------
// Replacing the definitions in use happens in two steps, so that a save can do everything
// that needs memory before it writes to flash:
//   stage():  the new list, built from `defs` (moved out of it, nothing is copied). Its one
//             allocation is checked first: without C++ exceptions a failed allocation inside
//             std::vector ends in abort(), i.e. a reboot.
//   commit(): takes over history and counters of definitions that keep their id and swaps the
//             lists. Allocates nothing, cannot fail.
static bool stage(std::vector<Def> &defs, std::vector<Payload> &next)
{
    size_t bytes = defs.size() * sizeof(Payload);
    if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < bytes + 1024)
        return false;
    next.reserve(defs.size());
    for (Def &d : defs)
    {
        next.emplace_back();
        next.back().def = std::move(d);
    }
    return true;
}

static void commit(std::vector<Payload> &next, bool defaults)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    for (Payload &p : next)
    {
        for (Payload &old : payloads)
        {
            if (old.def.id != p.def.id)
                continue;
            // keep history and counter; a pending message of the old definition is dropped
            p.rt.counter = old.rt.counter;
            p.rt.up = old.rt.up;
            p.rt.up.pending = false;
            p.rt.lastUplinkTime = old.rt.lastUplinkTime;
            p.rt.lastInputMs = old.rt.lastInputMs;
            p.rt.lastTopic = std::move(old.rt.lastTopic); // the old list is dropped below
            p.rt.lastInput = std::move(old.rt.lastInput);
            p.rt.posTaken = old.rt.posTaken; // an uplink of the old definition may still be on its way
            p.rt.takenLat = old.rt.takenLat;
            p.rt.takenLng = old.rt.takenLng;
            p.rt.posSent = old.rt.posSent;
            p.rt.sentLat = old.rt.sentLat;
            p.rt.sentLng = old.rt.sentLng;
        }
    }
    payloads.swap(next);
    usingDefaults = defaults;
    generation++;
    xSemaphoreGive(lock);
}

// Boot: stage and commit at once. `defs` is emptied.
static bool apply(std::vector<Def> &defs, bool defaults)
{
    std::vector<Payload> next;
    if (!stage(defs, next))
        return false;
    commit(next, defaults);
    return true;
}

// Characters in all texts of a list: as sent (the fields parseDef() takes over) and as held in
// `defs`. An Arduino String that cannot get memory ends up empty without an error, so equal
// sums are the check that parseAll() lost nothing.
static size_t textLength(JsonVariantConst v)
{
    return strlen(v | "");
}

static size_t textLength(JsonArrayConst list)
{
    size_t n = 0;
    for (JsonObjectConst o : list)
    {
        n += textLength(o["id"]) + textLength(o["name"]);
        JsonObjectConst source = o["source"];
        if (strcmp(source["type"] | "", SOURCE_NAMES[SRC_MQTT]) == 0)
            n += textLength(source["topic"]) + textLength(source["root"]);
        for (JsonObjectConst f : o["fields"].as<JsonArrayConst>())
            n += textLength(f["name"]) + textLength(f["path"]);
    }
    return n;
}

static size_t textLength(const std::vector<Def> &defs)
{
    size_t n = 0;
    for (const Def &d : defs)
    {
        n += d.id.length() + d.name.length() + d.topic.length() + d.root.length();
        for (const Field &f : d.fields)
            n += f.name.length() + f.path.length();
    }
    return n;
}

static bool parseJsonList(const char *json, std::vector<Def> &defs, String &error)
{
    DynamicJsonDocument doc(24576);
    DeserializationError err = deserializeJson(doc, json);
    if (err)
        return fail(error, String("invalid JSON: ") + err.c_str());
    return parseAll(doc.as<JsonArrayConst>(), defs, error);
}

static void loadDefaults()
{
    std::vector<Def> defs;
    String error;
    if (!parseJsonList(DEFAULT_PAYLOADS_JSON, defs, error))
        Serial.printf("Payloads: compiled-in defaults invalid: %s\n", error.c_str());
    if (!apply(defs, true))
        Serial.println(F("Payloads: not enough free memory for the default definitions"));
}

void payloadsInit()
{
    String stored;
    Preferences p;
    if (p.begin("config", true))
    {
        size_t n = p.isKey("payloads") ? p.getBytesLength("payloads") : 0;
        if (n && n <= PAYLOADS_MAX_JSON)
        {
            std::unique_ptr<char[]> buf(new char[n + 1]);
            p.getBytes("payloads", buf.get(), n);
            buf[n] = 0;
            stored = buf.get();
            if (stored.length() != n) // the String could not take all of it
            {
                Serial.printf("Payloads: stored definitions not loaded (%u bytes, not enough free memory)\n", (unsigned)n);
                stored = "";
            }
        }
        else if (n)
            Serial.printf("Payloads: stored definitions ignored (%u bytes, max %u)\n", (unsigned)n, (unsigned)PAYLOADS_MAX_JSON);
        p.end();
    }
    if (stored.length())
    {
        std::vector<Def> defs;
        String error;
        if (parseJsonList(stored.c_str(), defs, error))
        {
            size_t count = defs.size();
            if (apply(defs, false))
            {
                Serial.printf("Payloads: %u definitions loaded\n", (unsigned)count);
                return;
            }
            error = "not enough free memory";
        }
        Serial.printf("Payloads: stored definitions invalid (%s), using defaults\n", error.c_str());
    }
    loadDefaults();
    Serial.printf("Payloads: %u default definitions\n", (unsigned)payloads.size());
}

// Capacity of the JsonDocument that holds one definition as built by defToJson(): strings are
// copied (id, name, topic, root, field name and path), type names are not.
static size_t defDocCapacity(const Def &d)
{
    size_t strings = d.id.length() + d.name.length() + d.topic.length() + d.root.length() + 4;
    for (const Field &f : d.fields)
        strings += f.name.length() + f.path.length() + 2;
    return JSON_OBJECT_SIZE(6) + JSON_OBJECT_SIZE(4) + JSON_ARRAY_SIZE(d.fields.size()) +
           d.fields.size() * JSON_OBJECT_SIZE(5) + strings + 64;
}

// The definitions as one compact JSON array, written into `list` one definition at a time: a
// document holding all of them (24 KB) does not fit next to the request's own 24 KB document
// on boards without PSRAM.
static PayloadsSaveResult writeDefs(const std::vector<Def> &defs, JsonListWriter &list, String &error)
{
    for (const Def &d : defs)
    {
        DynamicJsonDocument doc(defDocCapacity(d));
        if (doc.capacity() == 0)
            return error = "not enough free memory to save the definitions, try again", PayloadsSaveResult::NoMemory;
        defToJson(d, doc.to<JsonObject>());
        if (doc.overflowed()) // defDocCapacity() is wrong: never store a definition with parts missing
            return error = "payload '" + d.id + "': internal error (definition does not fit its buffer)", PayloadsSaveResult::StorageFailed;
        list.add(doc);
    }
    list.finish();
    return PayloadsSaveResult::Ok;
}

// NVS entries (32 bytes each) that can still be written. One page (126 entries) is the reserve
// for garbage collection and never available; erased entries are (the garbage collection gets
// them back), although nvs_get_stats() does not count them as free.
static size_t nvsFreeEntries()
{
    nvs_stats_t st = {};
    if (nvs_get_stats(NULL, &st) != ESP_OK || st.total_entries < 126 + st.used_entries)
        return 0;
    return st.total_entries - 126 - st.used_entries;
}

// Entries a blob of `length` bytes takes: its data, one header per chunk (a chunk ends with its
// page, the partition has 4 usable pages) and the index entry. 0 bytes = no blob.
static size_t nvsBlobEntries(size_t length)
{
    return length ? (length + 31) / 32 + 4 + 1 : 0;
}

static PayloadsSaveResult saveFailed(PayloadsSaveResult result, const String &error)
{
    Serial.printf("Payloads: NOT saved, stored definitions unchanged: %s (free heap %u bytes, largest block %u)\n", error.c_str(),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    return result;
}

// `defs` as compact JSON in a buffer of exactly its size; `length` = 0 and no buffer on failure.
static PayloadsSaveResult serialiseDefs(const std::vector<Def> &defs, std::unique_ptr<char[]> &json, size_t &length, String &error)
{
    json.reset();
    length = 0;
    // 1. size of the text, 2. a buffer of exactly that size, 3. the text
    JsonListWriter measure(nullptr, 0);
    PayloadsSaveResult result = writeDefs(defs, measure, error);
    if (result != PayloadsSaveResult::Ok)
        return result;
    const size_t need = measure.needed();
    if (need > PAYLOADS_MAX_JSON)
    {
        error = "definitions too large: " + String(need) + " bytes to store, max " + String(PAYLOADS_MAX_JSON) +
                " (remove payloads or fields, or shorten names and paths)";
        return PayloadsSaveResult::TooLarge;
    }
    json.reset(new (std::nothrow) char[need + 1]);
    if (!json)
        return error = "not enough free memory to save the definitions, try again", PayloadsSaveResult::NoMemory;
    JsonListWriter list(json.get(), need + 1);
    result = writeDefs(defs, list, error);
    if (result == PayloadsSaveResult::Ok && (!list.complete() || list.length() != need || strlen(json.get()) != need))
    {
        error = "internal error: definitions not serialised completely (" + String(list.length()) + " of " + String(need) + " bytes)";
        result = PayloadsSaveResult::StorageFailed;
    }
    if (result != PayloadsSaveResult::Ok)
        json.reset();
    else
        length = need;
    return result;
}

static bool putDefs(Preferences &p, const char *json, size_t length)
{
    return p.putBytes("payloads", json, length) == length && p.getBytesLength("payloads") == length;
}

// Writes the definitions (takes over `json`); false = the definitions stored before are still
// there, unchanged.
//
// NVS writes a new blob completely before it drops the old one, so a failed write changes
// nothing, but both have to fit at that moment, and the NVS partition (20 KB, about 12 KB of it
// left for the definitions) cannot hold two large lists. Then the old one has to go first. That
// is only done when the new one will fit afterwards; should the write fail all the same, the
// old list is written back from the definitions in use (they are what was stored). Only a
// power loss in those milliseconds loses the stored definitions (defaults at the next boot).
static bool storeDefs(Preferences &p, std::unique_ptr<char[]> &json, size_t length)
{
    if (putDefs(p, json.get(), length))
        return true;
    size_t oldLength = p.isKey("payloads") ? p.getBytesLength("payloads") : 0;
    if (oldLength == 0 || nvsFreeEntries() + nvsBlobEntries(oldLength) < nvsBlobEntries(length))
        return false; // no room even without the old list: leave it where it is
    Serial.printf("Payloads: no room for old and new definitions together (%u + %u bytes), replacing in place\n",
                  (unsigned)oldLength, (unsigned)length);
    p.remove("payloads");
    if (putDefs(p, json.get(), length))
        return true;

    // Not expected. Put back what was stored: the definitions in use, unless those are the defaults.
    Serial.println(F("Payloads: ERROR: writing the new definitions failed after the old ones were removed"));
    json.reset(); // its memory is needed for the old list
    std::vector<Def> running;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool hadStored = !usingDefaults;
    for (const Payload &pl : payloads)
        running.push_back(pl.def);
    xSemaphoreGive(lock);
    String ignored;
    size_t runningLength = 0;
    if (hadStored && serialiseDefs(running, json, runningLength, ignored) == PayloadsSaveResult::Ok && putDefs(p, json.get(), runningLength))
        Serial.println(F("Payloads: the definitions stored before were written back"));
    else
        Serial.println(F("Payloads: ERROR: the definitions stored before are lost; the ones in use stay active until the next "
                         "reboot (then: defaults). Save them again."));
    return false;
}

PayloadsSaveResult payloadsSave(JsonArrayConst in, String &error)
{
    static const char NO_MEMORY[] = "not enough free memory to save the definitions, try again";
    std::vector<Def> defs;
    if (!parseAll(in, defs, error))
        return PayloadsSaveResult::Invalid;
    if (textLength(defs) != textLength(in)) // a String stayed empty: do not store half a list
        return error = NO_MEMORY, saveFailed(PayloadsSaveResult::NoMemory, error);

    std::unique_ptr<char[]> json;
    size_t length = 0;
    PayloadsSaveResult result = serialiseDefs(defs, json, length, error);
    if (result != PayloadsSaveResult::Ok)
        return saveFailed(result, error);

    // Everything that needs memory is done before the write to flash: a save that is stored
    // but cannot be applied would only show up after the next reboot.
    const size_t count = defs.size();
    std::vector<Payload> next;
    if (!stage(defs, next))
        return error = NO_MEMORY, saveFailed(PayloadsSaveResult::NoMemory, error);

    Preferences p;
    if (!p.begin("config", false))
    {
        error = "settings storage (NVS) not available";
        return saveFailed(PayloadsSaveResult::StorageFailed, error);
    }
    bool written = storeDefs(p, json, length);
    p.end();
    if (!written)
    {
        error = "settings storage (NVS) full or not writable: " + String(length) + " bytes needed, " + String(nvsFreeEntries() * 32) + " bytes free";
        return saveFailed(PayloadsSaveResult::StorageFailed, error);
    }
    commit(next, false);
    Serial.printf("Payloads: %u definitions saved (%u bytes)\n", (unsigned)count, (unsigned)length);
    return PayloadsSaveResult::Ok;
}

void payloadsResetDefaults()
{
    Preferences p;
    if (p.begin("config", false))
    {
        if (p.isKey("payloads"))
            p.remove("payloads");
        p.end();
    }
    loadDefaults();
}

// ---------------------------------------------------------------------------
// JSON for API/MQTT
// ---------------------------------------------------------------------------
void payloadsConfigJson(JsonObject out)
{
    JsonArray arr = out.createNestedArray("payloads");
    xSemaphoreTake(lock, portMAX_DELAY);
    for (const Payload &p : payloads)
        defToJson(p.def, arr.createNestedObject());
    out["defaults"] = usingDefaults;
    xSemaphoreGive(lock);

    JsonObject limits = out.createNestedObject("limits");
    limits["maxPayloads"] = PAYLOADS_MAX;
    limits["maxFields"] = PAYLOAD_MAX_FIELDS;
    limits["maxBytes"] = loraMaxPayloadBytes(); // single-channel network: its DR's limit
    limits["singleChannel"] = nodeConfig.singleChannel;
    limits["maxStoredBytes"] = PAYLOADS_MAX_JSON;
    limits["maxMqttMessage"] = PAYLOAD_MAX_INPUT;
    JsonObject sources = out.createNestedObject("sources");
    sources["mqtt"] = true;
#ifdef HAS_GPS
    sources["gps"] = true;
#else
    sources["gps"] = false;
#endif
    sources["interval"] = true;
}

void payloadsStatusJson(JsonObject parent)
{
    JsonArray arr = parent.createNestedArray("payloads");
    uint32_t now = millis();
    xSemaphoreTake(lock, portMAX_DELAY);
    for (const Payload &p : payloads)
    {
        JsonObject o = arr.createNestedObject();
        o["id"] = p.def.id;
        o["fPort"] = p.def.fPort;
        o["enabled"] = p.def.enabled;
        o["source"] = SOURCE_NAMES[p.def.source];
        o["size"] = p.def.size;
        o["counter"] = p.rt.counter;
        o["pending"] = p.rt.up.pending;
        if (p.rt.lastInputMs)
        {
            JsonObject in = o.createNestedObject("lastInput");
            in["uptimeMs"] = p.rt.lastInputMs;
            in["topic"] = p.rt.lastTopic;
        }
        else
            o["lastInput"] = nullptr;
        if (p.rt.up.sent) // transmitted, not only handed to the LoRaWAN task
        {
            JsonObject up = o.createNestedObject("lastUplink");
            up["uptimeMs"] = p.rt.up.lastUplinkMs;
            addTime(up, "time", p.rt.lastUplinkTime);
        }
        else
            o["lastUplink"] = nullptr;
        // seconds until the next uplink may be queued (mqtt: rate limit)
        o["nextInS"] = p.rt.up.nextInS(now, p.def.intervalS, p.def.source == SRC_MQTT);
        if (p.rt.note.length())
            o["note"] = p.rt.note;
        else
            o["note"] = nullptr;
    }
    xSemaphoreGive(lock);
}

// ---------------------------------------------------------------------------
// Sources
// ---------------------------------------------------------------------------
static void storePending(Payload &p, JsonVariantConst input)
{
    Context ctx = {(uint32_t)deviceTimeOrZero(), ++p.rt.counter, millis() / 1000};
    p.rt.length = encode(p.def, applyRoot(p.def, input), ctx, p.rt.data, JsonObject());
    p.rt.up.store(millis()); // a newer message replaces one that is still waiting
    p.rt.note = "";
}

// Is this value of an MQTT message part of a definition (enabled or not)? `lock` is held.
static bool fieldDefined(void *, const char *topic, const char *root, const char *path)
{
    for (const Payload &p : payloads)
    {
        if (p.def.source != SRC_MQTT || !PicoMQTT::Subscriber::topic_matches(p.def.topic.c_str(), topic))
            continue;
        for (const Field &f : p.def.fields)
            if (sensorPathEquals(p.def.root.c_str(), f.path.c_str(), root, path))
                return true;
    }
    return false;
}

void payloadsSuggestionsJson(JsonObject out)
{
    out["timeoutS"] = SUGGESTIONS_TIMEOUT_S;
    JsonArray arr = out.createNestedArray("suggestions");
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!detector)
        detector = new (std::nothrow) SensorDetector();
    detectorAskedMs = millis();
    if (detector)
    {
        detector->prune(fieldDefined, nullptr); // definitions may have changed
        for (int i = 0; i < SENSOR_DETECT_SOURCES; i++)
        {
            const SensorDetector::Source *src = detector->source(i);
            if (!src)
                continue;
            JsonObject o = arr.createNestedObject();
            JsonObject s = o.createNestedObject("source");
            s["type"] = SOURCE_NAMES[SRC_MQTT];
            s["topic"] = String(src->topic);
            if (src->root[0])
                s["root"] = String(src->root);
            o["uptimeMs"] = src->lastMs;
            JsonArray fields = o.createNestedArray("fields");
            SensorSuggestion sg;
            for (int j = 0; j < SENSOR_DETECT_FIELDS; j++)
            {
                if (!detector->suggestion(i, j, sg))
                    continue;
                JsonObject f = fields.createNestedObject();
                f["name"] = String(sg.name);
                f["path"] = String(sg.path);
                f["type"] = sg.type;
                if (sg.scale != 1)
                    f["scale"] = sg.scale;
                f["value"] = sg.value;
                f["kind"] = sg.kind;
            }
        }
    }
    out["overflow"] = detector && detector->overflow; // more seen than the table holds
    xSemaphoreGive(lock);
}

void payloadsOnMqtt(const char *topic, const char *payload, size_t length)
{
    xSemaphoreTake(configLock, portMAX_DELAY);
    String own = nodeConfig.mqttPrefix + "/";
    xSemaphoreGive(configLock);
    if (strncmp(topic, own.c_str(), own.length()) == 0)
        return; // our own status/uplink messages

    xSemaphoreTake(lock, portMAX_DELAY);
    if (detector)
        detector->feed(topic, payload, length, millis(), fieldDefined, nullptr);
    DynamicJsonDocument *doc = nullptr;
    DeserializationError err;
    for (Payload &p : payloads)
    {
        if (!p.def.enabled || p.def.source != SRC_MQTT || !PicoMQTT::Subscriber::topic_matches(p.def.topic.c_str(), topic))
            continue;
        if (!doc)
        {
            doc = new DynamicJsonDocument(length * 2 + 1024);
            err = deserializeJson(*doc, payload, length);
        }
        p.rt.lastInputMs = millis();
        p.rt.lastTopic = topic;
        p.rt.lastInput = payload;
        if (err)
        {
            p.rt.note = String("last message is not valid JSON: ") + err.c_str();
            continue;
        }
        storePending(p, doc->as<JsonVariantConst>());
        Serial.printf("Payloads: '%s' from %s (%u bytes pending)\n", p.def.id.c_str(), topic, p.rt.length);
    }
    xSemaphoreGive(lock);
    delete doc;
}

void payloadsTick()
{
    uint32_t now = millis();
    uint32_t minDistanceM = nodeConfig.gpsMinDistanceM, maxSilenceS = nodeConfig.gpsMaxSilenceS;
    std::vector<size_t> due;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (detector && millis() - detectorAskedMs > SUGGESTIONS_TIMEOUT_S * 1000UL)
    {
        delete detector; // nobody looks at the suggestions any more
        detector = nullptr;
    }
    uint32_t gen = generation;
    for (size_t i = 0; i < payloads.size(); i++)
    {
        Payload &p = payloads[i];
        if (!p.def.enabled || p.def.source == SRC_MQTT || !p.rt.up.due(now, p.def.intervalS * 1000UL))
            continue;
        if (p.def.source == SRC_GPS)
        {
#ifdef HAS_GPS
            GpsStatus g = getGpsStatus();
            if (!g.present)
                p.rt.note = "no data from the GPS receiver";
            else if (!g.fix)
                p.rt.note = "waiting for a GPS fix";
            else if (gpsInGeofence(g.lat, g.lng))
                p.rt.note = "inside a geofence";
            else
            {
                float distanceM = p.rt.posSent ? gpsDistanceM(p.rt.sentLat, p.rt.sentLng, g.lat, g.lng) : NAN;
                uint32_t silentS = p.rt.up.sent ? (now - p.rt.up.lastUplinkMs) / 1000 : UINT32_MAX; // since it was on air
                GpsUplinkReason r = gpsUplinkDecision(minDistanceM, maxSilenceS, p.rt.posSent, distanceM, g.hdop, silentS);
                if (r == GPS_UPLINK_SKIP)
                {
                    p.rt.note = "moved " + String(distanceM, 0) + " of " + String(minDistanceM) + " m";
                    if (!isnan(g.hdop) && g.hdop > GPS_MOVE_MAX_HDOP)
                        p.rt.note += " (HDOP " + String(g.hdop, 1) + " too poor to count)";
                    if (maxSilenceS)
                        p.rt.note += ", heartbeat in " + String(maxSilenceS - silentS) + " s";
                }
                else
                {
                    if (r != GPS_UPLINK_ALWAYS)
                        Serial.printf("Payloads: '%s' due (%s, %.0f m)\n", p.def.id.c_str(), gpsUplinkReasonName(r), distanceM);
                    due.push_back(i);
                }
            }
#else
            p.rt.note = "this board has no GPS";
#endif
            continue;
        }
        due.push_back(i);
    }
    xSemaphoreGive(lock);
    if (due.empty())
        return;

#ifdef HAS_GPS
    GpsStatus g = getGpsStatus(); // the position encoded below (same snapshot, read just before)
#endif
    DynamicJsonDocument status(8192);
    bool ok = buildStatusDoc(status);
    xSemaphoreTake(lock, portMAX_DELAY);
    if (gen == generation)
        for (size_t i : due)
        {
            Payload &p = payloads[i];
            if (!ok)
            {
                p.rt.note = "status document too large";
                continue;
            }
            storePending(p, status.as<JsonVariantConst>());
#ifdef HAS_GPS
            p.rt.posPending = p.def.source == SRC_GPS && g.lastFixMs;
            p.rt.pendingLat = g.lat;
            p.rt.pendingLng = g.lng;
#endif
        }
    xSemaphoreGive(lock);
}

linkMessage *payloadsTakeUplink()
{
    uint32_t now = millis();
    xSemaphoreTake(lock, portMAX_DELAY);
    Payload *best = nullptr;
    for (Payload &p : payloads)
    {
        if (!p.rt.up.pending || !p.def.enabled)
            continue;
        if (p.def.source == SRC_MQTT && p.rt.up.rateLimited(now, p.def.intervalS * 1000UL))
            continue; // rate limit; the newest message keeps waiting
        if (!best || now - p.rt.up.pendingSinceMs > now - best->rt.up.pendingSinceMs)
            best = &p; // longest waiting first
    }
    linkMessage *msg = nullptr;
    if (best)
    {
        msg = (linkMessage *)pvPortMalloc(sizeof(linkMessage));
        uint8_t *data = (uint8_t *)pvPortMalloc(best->rt.length ? best->rt.length : 1);
        if (msg && data)
        {
            memcpy(data, best->rt.data, best->rt.length);
            msg->fport = best->def.fPort;
            msg->length = best->rt.length;
            msg->data = data;
            best->rt.up.take(now); // not sent yet: payloadsUplinkSent() follows when it is
            // the position goes with the message: it is the "last sent" one once it was on air
            best->rt.posTaken = best->rt.posPending;
            best->rt.posPending = false;
            best->rt.takenLat = best->rt.pendingLat;
            best->rt.takenLng = best->rt.pendingLng;
        }
        else
        {
            vPortFree(msg);
            vPortFree(data);
            msg = nullptr;
        }
    }
    xSemaphoreGive(lock);
    return msg;
}

bool payloadsPendingOnPort(uint8_t fPort)
{
    bool pending = false;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (const Payload &p : payloads)
        if (p.def.enabled && p.rt.up.pending && p.def.fPort == fPort)
            pending = true;
    xSemaphoreGive(lock);
    return pending;
}

void payloadsUplinkSent(uint8_t fPort)
{
    uint32_t now = millis();
    time_t t = deviceTimeOrZero();
    xSemaphoreTake(lock, portMAX_DELAY);
    for (Payload &p : payloads)
        if (p.def.fPort == fPort) // at most one: fPorts are unique
        {
            p.rt.up.transmitted(now);
            p.rt.lastUplinkTime = t;
            if (p.rt.posTaken) // gps source: distances are measured from this position now
            {
                p.rt.posTaken = false;
                p.rt.posSent = true;
                p.rt.sentLat = p.rt.takenLat;
                p.rt.sentLng = p.rt.takenLng;
#ifdef HAS_GPS
                gpsSetSentPosition(p.rt.sentLat, p.rt.sentLng);
#endif
            }
        }
    xSemaphoreGive(lock);
}

// ---------------------------------------------------------------------------
// Web UI preview
// ---------------------------------------------------------------------------
bool payloadsTest(JsonObjectConst defJson, JsonVariantConst input, bool send, JsonObject out, String &error)
{
    Def d;
    if (!parseDef(defJson, d, error, "payload"))
        return false;

    uint16_t counter = 0;
    String lastInput;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (const Payload &p : payloads)
        if (p.def.id == d.id)
        {
            counter = p.rt.counter;
            lastInput = p.rt.lastInput;
        }
    xSemaphoreGive(lock);

    DynamicJsonDocument source(8192);
    if (input.isNull())
    {
        if (d.source == SRC_MQTT)
        {
            if (!lastInput.length())
                return fail(error, "no message on " + d.topic + " received yet; enter a sample message");
            if (deserializeJson(source, lastInput))
                return fail(error, "the last message on " + d.topic + " is not valid JSON");
        }
        else if (!buildStatusDoc(source))
            return fail(error, "status document too large");
        input = source.as<JsonVariantConst>();
    }
    out["input"] = input;

    uint8_t buf[PAYLOAD_MAX_BYTES];
    Context ctx = {(uint32_t)deviceTimeOrZero(), counter, millis() / 1000};
    size_t n = encode(d, applyRoot(d, input), ctx, buf, out.createNestedObject("values"));
    JsonArray bytes = out.createNestedArray("bytes");
    for (size_t i = 0; i < n; i++)
        bytes.add(buf[i]);
    out["size"] = n;
    if (send)
    {
        if (RadioLibTask == NULL)
            return fail(error, "LoRaWAN is not running");
        if (!loraQueueUplink(d.fPort, buf, n))
            return fail(error, "uplink queue full");
    }
    out["queued"] = send;
    return true;
}
