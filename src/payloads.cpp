#include "payloads.h"
#include "payload-uplink.h"
#include "default-payloads.h"
#include "config.h"
#include "status.h"
#include "sensor-detect.h"
#include <Preferences.h>
#include <nvs.h>
#include <memory>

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
static void apply(std::vector<Def> &defs, bool defaults)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    std::vector<Payload> next;
    for (Def &d : defs)
    {
        Payload p;
        p.def = d;
        for (const Payload &old : payloads)
        {
            if (old.def.id != d.id)
                continue;
            // keep history and counter; a pending message of the old definition is dropped
            p.rt.counter = old.rt.counter;
            p.rt.up = old.rt.up;
            p.rt.up.pending = false;
            p.rt.lastUplinkTime = old.rt.lastUplinkTime;
            p.rt.lastInputMs = old.rt.lastInputMs;
            p.rt.lastTopic = old.rt.lastTopic;
            p.rt.lastInput = old.rt.lastInput;
            p.rt.posTaken = old.rt.posTaken; // an uplink of the old definition may still be on its way
            p.rt.takenLat = old.rt.takenLat;
            p.rt.takenLng = old.rt.takenLng;
            p.rt.posSent = old.rt.posSent;
            p.rt.sentLat = old.rt.sentLat;
            p.rt.sentLng = old.rt.sentLng;
        }
        next.push_back(p);
    }
    payloads.swap(next);
    usingDefaults = defaults;
    generation++;
    xSemaphoreGive(lock);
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
    apply(defs, true);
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
        }
        p.end();
    }
    if (stored.length())
    {
        std::vector<Def> defs;
        String error;
        if (parseJsonList(stored.c_str(), defs, error))
        {
            apply(defs, false);
            Serial.printf("Payloads: %u definitions loaded\n", (unsigned)defs.size());
            return;
        }
        Serial.printf("Payloads: stored definitions invalid (%s), using defaults\n", error.c_str());
    }
    loadDefaults();
    Serial.printf("Payloads: %u default definitions\n", (unsigned)payloads.size());
}

bool payloadsSave(JsonArrayConst in, String &error)
{
    std::vector<Def> defs;
    if (!parseAll(in, defs, error))
        return false;

    String json;
    {
        DynamicJsonDocument doc(24576);
        JsonArray arr = doc.to<JsonArray>();
        for (const Def &d : defs)
            defToJson(d, arr.createNestedObject());
        if (doc.overflowed())
            return fail(error, "definitions too large");
        serializeJson(doc, json);
    }
    if (json.length() > PAYLOADS_MAX_JSON)
        return fail(error, "definitions too large: " + String(json.length()) + " bytes stored, max " + String(PAYLOADS_MAX_JSON));

    Preferences p;
    if (!p.begin("config", false))
        return fail(error, "settings storage (NVS) not available");
    size_t written = p.putBytes("payloads", json.c_str(), json.length());
    p.end();
    if (written != json.length())
    {
        nvs_stats_t st = {};
        nvs_get_stats(NULL, &st);
        return fail(error, "settings storage (NVS) full: " + String(json.length()) + " bytes needed, " +
                               String(st.free_entries * 32) + " bytes free");
    }
    apply(defs, false);
    Serial.printf("Payloads: %u definitions saved (%u bytes)\n", (unsigned)defs.size(), json.length());
    return true;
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
