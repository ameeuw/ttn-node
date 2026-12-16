#ifndef SENSOR_DETECT_H_
#define SENSOR_DETECT_H_

// Sensor detection: suggests payload fields from the MQTT messages seen on the broker.
//
// feed() scans a JSON message once (no DOM, no heap) and remembers its numeric leaves as
// candidates: topic, JSON root (Tasmota wraps STATUS answers in "StatusSNS" etc.), path,
// last value, range and decimals seen. suggestion() turns a candidate into a payload field
// {name, path, type, scale} (payloads.h): known quantities by their key (Tasmota naming),
// anything else by its value range.
//
// Memory is fixed: SENSOR_DETECT_SOURCES topics and SENSOR_DETECT_FIELDS candidates
// (sizeof(SensorDetector), ~3 KB). Messages are not stored. Longer topics/paths, values
// nested deeper than SENSOR_DETECT_DEPTH, strings, booleans and keys containing a dot are
// ignored; when the table is full, known quantities replace unknown ones and `overflow` is set.
//
// Plain C++ (no Arduino), tested on the host: test/test_sensor_detect.

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SENSOR_DETECT_SOURCES 8
#define SENSOR_DETECT_FIELDS 40
#define SENSOR_DETECT_TOPIC_LEN 48 // sizes include the terminating 0
#define SENSOR_DETECT_ROOT_LEN 16
#define SENSOR_DETECT_PATH_LEN 40
#define SENSOR_DETECT_NAME_LEN 25 // payload field names: max 24 characters
#define SENSOR_DETECT_DEPTH 8
#define SENSOR_DETECT_ARRAY_ITEMS 4 // e.g. three phases: ENERGY.Power.0 .. .2

// true if "<rootA>.<pathA>" and "<rootB>.<pathB>" name the same value (roots may be empty)
static inline bool sensorPathEquals(const char *rootA, const char *pathA, const char *rootB, const char *pathB)
{
    if (strcmp(rootA, rootB) == 0)
        return strcmp(pathA, pathB) == 0;
    if (*rootA && *rootB)
        return false;
    const char *root = *rootA ? rootA : rootB;   // the side with a root ...
    const char *path = *rootA ? pathA : pathB;
    const char *full = *rootA ? pathB : pathA;   // ... against the side with the full path
    size_t n = strlen(root);
    return strncmp(full, root, n) == 0 && full[n] == '.' && strcmp(full + n + 1, path) == 0;
}

struct SensorSuggestion
{
    const char *path;
    char name[SENSOR_DETECT_NAME_LEN];
    const char *type; // u8 i8 u16 i16 u32 i32 f32
    uint16_t scale;
    double value;     // last value seen
    const char *kind; // temperature, humidity, ..., "value" = not recognised
};

class SensorDetector
{
public:
    // Is this value already part of a payload definition? (Asked before a candidate is added.)
    typedef bool (*DefinedFn)(void *ctx, const char *topic, const char *root, const char *path);

    struct Source
    {
        char topic[SENSOR_DETECT_TOPIC_LEN]; // "" = free
        char root[SENSOR_DETECT_ROOT_LEN];
        uint32_t lastMs; // last message with a candidate
    };

    bool overflow = false; // more seen than fits

    SensorDetector() { clear(); }

    void clear()
    {
        memset(sources, 0, sizeof(sources));
        memset(fields, 0, sizeof(fields));
        overflow = false;
    }

    // One MQTT message. False if it was ignored (not a JSON object, malformed, cmnd/ topic,
    // topic too long). Candidates found before a syntax error are kept.
    bool feed(const char *topic, const char *json, size_t length, uint32_t nowMs, DefinedFn defined = nullptr, void *ctx = nullptr)
    {
        if (strncmp(topic, "cmnd/", 5) == 0 || strlen(topic) >= SENSOR_DETECT_TOPIC_LEN)
            return false;
        Scan s = {json, json + length, topic, nowMs, defined, ctx, {0}, {0}};
        skipSpace(s);
        if (s.p >= s.end || *s.p != '{')
            return false;
        return scanValue(s, 0, 0, true);
    }

    // Drops the candidates that are defined by now and the sources without candidates.
    void prune(DefinedFn defined, void *ctx)
    {
        for (Field &f : fields)
            if (f.path[0] && defined(ctx, sources[f.source].topic, sources[f.source].root, f.path))
                f.path[0] = 0;
        for (int i = 0; i < SENSOR_DETECT_SOURCES; i++)
        {
            bool used = false;
            for (const Field &f : fields)
                used = used || (f.path[0] && f.source == i);
            if (!used)
                sources[i].topic[0] = 0;
        }
    }

    // Iterate: for each source(i) != nullptr, each suggestion(i, j, out) that returns true.
    const Source *source(int i) const
    {
        return i >= 0 && i < SENSOR_DETECT_SOURCES && sources[i].topic[0] ? &sources[i] : nullptr;
    }

    bool suggestion(int sourceIndex, int j, SensorSuggestion &out) const
    {
        if (j < 0 || j >= SENSOR_DETECT_FIELDS || !fields[j].path[0] || fields[j].source != sourceIndex)
            return false;
        const Field &f = fields[j];
        const Kind &k = KINDS()[classify(f.path)];
        out.path = f.path;
        out.value = f.value;
        out.kind = k.name;
        chooseType(f, k, out);

        // Name: the key ("temperature"); with the parent ("bme280Temperature") or a number
        // if another candidate of the same topic would get the same name.
        char other[SENSOR_DETECT_NAME_LEN];
        makeName(f.path, false, out.name);
        bool unique = true;
        for (int i = 0; i < SENSOR_DETECT_FIELDS && unique; i++)
            if (i != j && fields[i].path[0] && fields[i].source == f.source)
            {
                makeName(fields[i].path, false, other);
                unique = strcmp(other, out.name) != 0;
            }
        if (unique)
            return true;
        makeName(f.path, true, out.name);
        for (int i = 0; i < SENSOR_DETECT_FIELDS; i++)
            if (i != j && fields[i].path[0] && fields[i].source == f.source)
            {
                makeName(fields[i].path, true, other);
                if (strcmp(other, out.name) == 0)
                {
                    char number[4];
                    snprintf(number, sizeof(number), "%d", j);
                    size_t keep = SENSOR_DETECT_NAME_LEN - 1 - strlen(number);
                    if (strlen(out.name) > keep)
                        out.name[keep] = 0;
                    strcat(out.name, number);
                    break;
                }
            }
        return true;
    }

private:
    struct Field
    {
        char path[SENSOR_DETECT_PATH_LEN]; // "" = free
        double value;
        float min, max;
        uint8_t source;
        uint8_t decimals; // most decimals seen (max 3)
    };

    struct Kind
    {
        const char *name;
        const char *type; // nullptr: by range
        uint16_t scale;
    };
    enum
    {
        K_VALUE,
        K_COUNTER,
        K_TEMPERATURE,
        K_HUMIDITY,
        K_PRESSURE,
        K_ENERGY,
        K_FACTOR,
        K_POWER,
        K_VOLTAGE,
        K_CURRENT,
        K_FREQUENCY
    };
    static const Kind *KINDS()
    {
        // Scales as in the built-in definitions (default-payloads.h).
        static const Kind kinds[] = {
            {"value", nullptr, 1},
            {"counter", "u32", 1},
            {"temperature", "i16", 10}, // 0.1 degrees
            {"humidity", "u16", 10},    // 0.1 %
            {"pressure", "u16", 10},    // 0.1 hPa
            {"energy", "u32", 1000},    // kWh -> Wh
            {"factor", "i8", 100},
            {"power", "i32", 10},      // 0.1 W, negative = feed-in
            {"voltage", "u16", 100},   // 0.01 V, up to 655 V
            {"current", "i16", 100},   // 0.01 A, up to +-327 A
            {"frequency", "u16", 100}, // 0.01 Hz
        };
        return kinds;
    }

    Source sources[SENSOR_DETECT_SOURCES];
    Field fields[SENSOR_DETECT_FIELDS];

    // ---- naming and types ----
    static bool contains(const char *s, size_t n, const char *lowerWord)
    {
        size_t w = strlen(lowerWord);
        for (size_t i = 0; i + w <= n; i++)
        {
            size_t k = 0;
            while (k < w && tolower((unsigned char)s[i + k]) == lowerWord[k])
                k++;
            if (k == w)
                return true;
        }
        return false;
    }

    // Splits "ENERGY.Power.1" into key "Power", parent "ENERGY" and index 1 (-1 = none).
    static void splitPath(const char *path, const char *&key, size_t &keyLen, const char *&parent, size_t &parentLen, int &index)
    {
        const char *seg[3] = {nullptr, nullptr, nullptr}; // the last three segments
        for (const char *p = path;; p = strchr(p, '.') + 1)
        {
            seg[0] = seg[1], seg[1] = seg[2], seg[2] = p;
            if (!strchr(p, '.'))
                break;
        }
        index = -1;
        if (isdigit((unsigned char)*seg[2]) && seg[1])
        {
            index = atoi(seg[2]);
            seg[2] = seg[1], seg[1] = seg[0];
        }
        key = seg[2];
        keyLen = strcspn(key, ".");
        parent = seg[1];
        parentLen = parent ? strcspn(parent, ".") : 0;
    }

    static int classify(const char *path)
    {
        const char *key, *parent;
        size_t n, pn;
        int index;
        splitPath(path, key, n, parent, pn, index);
        bool inEnergy = pn == 6 && contains(parent, pn, "energy");
        if ((pn == 7 && contains(parent, pn, "counter")) || contains(key, n, "counter"))
            return K_COUNTER;
        if (contains(key, n, "temperature") || contains(key, n, "dewpoint") || (n == 4 && contains(key, n, "temp")))
            return K_TEMPERATURE;
        if (contains(key, n, "humidity"))
            return K_HUMIDITY;
        if (contains(key, n, "pressure"))
            return K_PRESSURE;
        if (contains(key, n, "energy") ||
            (inEnergy && (strncmp(key, "Total", 5) == 0 || strncmp(key, "Today", 5) == 0 ||
                          strncmp(key, "Yesterday", 9) == 0 || strncmp(key, "Export", 6) == 0)))
            return K_ENERGY;
        if (contains(key, n, "factor"))
            return K_FACTOR;
        if (contains(key, n, "power"))
            return K_POWER;
        if (contains(key, n, "voltage"))
            return K_VOLTAGE;
        if (contains(key, n, "current"))
            return K_CURRENT;
        if (contains(key, n, "frequency"))
            return K_FREQUENCY;
        return K_VALUE;
    }

    // The smallest integer type that holds lo..hi (the largest value of a type means "no
    // value"), not smaller than `atLeast` bytes; f32 if none does.
    static const char *fitType(double lo, double hi, bool isSigned, int atLeast)
    {
        static const char *const U[] = {"u8", "u16", "u32"}, *const I[] = {"i8", "i16", "i32"};
        isSigned = isSigned || lo < 0;
        for (int i = 0, bits = 8; i < 3; i++, bits *= 2)
        {
            if (bits < atLeast * 8)
                continue;
            double max = isSigned ? ldexp(1, bits - 1) - 2 : ldexp(1, bits) - 2;
            double min = isSigned ? -ldexp(1, bits - 1) : 0;
            if (lo >= min && hi <= max)
                return isSigned ? I[i] : U[i];
        }
        return "f32";
    }

    static void chooseType(const Field &f, const Kind &k, SensorSuggestion &out)
    {
        if (k.type)
        {
            // the usual type of the quantity, wider if the values seen don't fit
            out.scale = k.scale;
            out.type = fitType(round(f.min * k.scale), round(f.max * k.scale), k.type[0] == 'i', k.type[1] == '8' ? 1 : k.type[1] == '1' ? 2 : 4);
        }
        else
        {
            // unknown quantity: keep the decimals seen, leave room for twice the range seen
            static const uint16_t POW10[] = {1, 10, 100, 1000};
            out.scale = POW10[f.decimals];
            out.type = fitType(round(f.min * out.scale * (f.min < 0 ? 2 : 1)), round(f.max * out.scale * (f.max > 0 ? 2 : 1)), false, 1);
        }
        if (out.type[0] == 'f')
            out.scale = 1;
    }

    // "Temperature" -> "temperature", "BME280" + "DewPoint" -> "bme280DewPoint",
    // "ENERGY.Total" -> "energyTotal", "ENERGY.Power.1" -> "power2"
    static void makeName(const char *path, bool withParent, char *out)
    {
        const char *key, *parent;
        size_t n, pn, len = 0;
        int index;
        splitPath(path, key, n, parent, pn, index);
        if (pn == 6 && contains(parent, pn, "energy") && classify(path) == K_ENERGY && !contains(key, n, "energy"))
            withParent = true; // "total", "today" say little on their own
        if (withParent && parent)
            appendCamel(out, len, parent, pn);
        appendCamel(out, len, key, n);
        if (len == 0 || isdigit((unsigned char)out[0])) // field names start with a letter
        {
            if (len == SENSOR_DETECT_NAME_LEN - 1)
                len--;
            memmove(out + 1, out, len++);
            out[0] = 'f';
        }
        out[len] = 0;
        if (index >= 0)
        {
            char number[12];
            snprintf(number, sizeof(number), "%d", index + 1);
            size_t keep = SENSOR_DETECT_NAME_LEN - 1 - strlen(number);
            if (len > keep)
                out[keep] = 0;
            strcat(out, number);
        }
    }

    // Appends the letters and digits of `s` in camel case. A leading run of capitals is
    // lowered ("BME280" -> "bme280", "ESP32Temperature" -> "esp32Temperature"); every word
    // but the first then starts with a capital.
    static void appendCamel(char *out, size_t &len, const char *s, size_t n)
    {
        bool firstWord = len == 0, capital = !firstWord;
        size_t run = 0;
        while (run < n && (isupper((unsigned char)s[run]) || isdigit((unsigned char)s[run])))
            run++;
        if (run > 1 && run < n && islower((unsigned char)s[run]) && isupper((unsigned char)s[run - 1]))
            run--; // the last capital starts the next word
        for (size_t i = 0; i < n && len < SENSOR_DETECT_NAME_LEN - 1; i++)
        {
            unsigned char c = s[i];
            if (!isalnum(c))
            {
                capital = len > 0; // "Total_in" -> "totalIn"
                continue;
            }
            if (i < run)
                c = tolower(c);
            out[len++] = capital ? toupper(c) : c;
            capital = false;
        }
    }

    // ---- JSON scanner ----
    struct Scan
    {
        const char *p, *end;
        const char *topic;
        uint32_t nowMs;
        DefinedFn defined;
        void *ctx;
        char root[SENSOR_DETECT_ROOT_LEN];
        char path[SENSOR_DETECT_PATH_LEN];
    };

    static void skipSpace(Scan &s)
    {
        while (s.p < s.end && isspace((unsigned char)*s.p))
            s.p++;
    }

    // Leaves p behind the closing quote. `plain` = no escapes inside.
    static bool scanString(Scan &s, const char *&start, size_t &length, bool &plain)
    {
        start = ++s.p;
        plain = true;
        while (s.p < s.end && *s.p != '"')
        {
            if (*s.p == '\\')
            {
                plain = false;
                s.p++;
            }
            s.p++;
        }
        if (s.p >= s.end)
            return false;
        length = s.p++ - start;
        return true;
    }

    // `usable`: s.path[0..pathLen) is the path of this value (otherwise it is only skipped).
    bool scanValue(Scan &s, size_t pathLen, int depth, bool usable)
    {
        skipSpace(s);
        if (s.p >= s.end || depth > SENSOR_DETECT_DEPTH)
            return false;
        char c = *s.p;
        if (c == '{')
        {
            s.p++;
            for (bool firstMember = true;; firstMember = false)
            {
                skipSpace(s);
                if (s.p < s.end && *s.p == '}' && firstMember)
                    break;
                const char *key;
                size_t n;
                bool plain;
                if (s.p >= s.end || *s.p != '"' || !scanString(s, key, n, plain))
                    return false;
                skipSpace(s);
                if (s.p >= s.end || *s.p++ != ':')
                    return false;
                skipSpace(s);

                size_t childLen = pathLen;
                bool isRoot = depth == 0 && plain && n < SENSOR_DETECT_ROOT_LEN && n > 6 && strncmp(key, "Status", 6) == 0 &&
                              s.p < s.end && *s.p == '{';
                bool ok = usable && plain && n > 0 && !memchr(key, '.', n);
                if (isRoot)
                {
                    memcpy(s.root, key, n); // Tasmota STATUS answer: paths start inside
                    s.root[n] = 0;
                }
                else if (ok && pathLen + (pathLen ? 1 : 0) + n < SENSOR_DETECT_PATH_LEN)
                {
                    if (pathLen)
                        s.path[childLen++] = '.';
                    memcpy(s.path + childLen, key, n);
                    childLen += n;
                }
                else
                    ok = false;
                if (!scanValue(s, childLen, depth + 1, ok))
                    return false;
                if (isRoot)
                    s.root[0] = 0;
                skipSpace(s);
                if (s.p < s.end && *s.p == '}')
                    break;
                if (s.p >= s.end || *s.p++ != ',')
                    return false;
            }
            s.p++;
            return true;
        }
        if (c == '[')
        {
            s.p++;
            for (int i = 0;; i++)
            {
                skipSpace(s);
                if (s.p < s.end && *s.p == ']' && i == 0)
                    break;
                size_t childLen = pathLen;
                bool ok = usable && pathLen > 0 && i < SENSOR_DETECT_ARRAY_ITEMS && pathLen + 2 < SENSOR_DETECT_PATH_LEN;
                if (ok)
                {
                    s.path[childLen++] = '.';
                    s.path[childLen++] = '0' + i;
                }
                if (!scanValue(s, childLen, depth + 1, ok))
                    return false;
                skipSpace(s);
                if (s.p < s.end && *s.p == ']')
                    break;
                if (s.p >= s.end || *s.p++ != ',')
                    return false;
            }
            s.p++;
            return true;
        }
        if (c == '"')
        {
            const char *start;
            size_t n;
            bool plain;
            return scanString(s, start, n, plain);
        }
        if (c == '-' || isdigit((unsigned char)c))
        {
            char text[32];
            size_t n = 0;
            while (s.p < s.end && (isdigit((unsigned char)*s.p) || (*s.p && strchr("+-.eE", *s.p))))
            {
                if (n < sizeof(text) - 1)
                    text[n++] = *s.p;
                s.p++;
            }
            text[n] = 0;
            char *stop;
            double value = strtod(text, &stop);
            if (*stop)
                return false;
            if (usable && pathLen && isfinite(value) && n < sizeof(text) - 1)
            {
                s.path[pathLen] = 0;
                const char *dot = strchr(text, '.');
                size_t decimals = dot ? strspn(dot + 1, "0123456789") : 0;
                if (strpbrk(text, "eE"))
                    decimals = value == round(value) ? 0 : 3;
                addValue(s, value, decimals > 3 ? 3 : decimals);
            }
            return true;
        }
        if (isalpha((unsigned char)c)) // true, false, null
        {
            while (s.p < s.end && isalpha((unsigned char)*s.p))
                s.p++;
            return true;
        }
        return false;
    }

    void addValue(Scan &s, double value, uint8_t decimals)
    {
        int src = -1, freeSrc = -1;
        for (int i = 0; i < SENSOR_DETECT_SOURCES; i++)
        {
            if (!sources[i].topic[0])
                freeSrc = freeSrc < 0 ? i : freeSrc;
            else if (strcmp(sources[i].topic, s.topic) == 0 && strcmp(sources[i].root, s.root) == 0)
                src = i;
        }
        int slot = -1;
        for (int i = 0; i < SENSOR_DETECT_FIELDS; i++)
        {
            Field &f = fields[i];
            if (!f.path[0])
                slot = slot < 0 ? i : slot;
            else if (f.source == src && strcmp(f.path, s.path) == 0)
            {
                f.value = value;
                f.min = fminf(f.min, (float)value);
                f.max = fmaxf(f.max, (float)value);
                f.decimals = decimals > f.decimals ? decimals : f.decimals;
                sources[src].lastMs = s.nowMs;
                return;
            }
        }

        // new candidate
        if (s.defined && s.defined(s.ctx, s.topic, s.root, s.path))
            return;
        if (src < 0 && freeSrc < 0)
        {
            overflow = true;
            return;
        }
        if (slot < 0)
        {
            overflow = true;
            if (classify(s.path) == K_VALUE)
                return;
            for (int i = 0; i < SENSOR_DETECT_FIELDS && slot < 0; i++)
                if (classify(fields[i].path) == K_VALUE)
                    slot = i; // a known quantity replaces an unknown one
            if (slot < 0)
                return;
        }
        if (src < 0)
        {
            src = freeSrc;
            strcpy(sources[src].topic, s.topic);
            strcpy(sources[src].root, s.root);
        }
        sources[src].lastMs = s.nowMs;
        Field &f = fields[slot];
        strcpy(f.path, s.path);
        f.value = value;
        f.min = f.max = (float)value;
        f.source = src;
        f.decimals = decimals;
    }
};

#endif
