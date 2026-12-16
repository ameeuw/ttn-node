#include "config.h"
#include "auth-hash.h"
#include <Preferences.h>
#include <bootloader_random.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <mbedtls/md.h>

NodeConfig nodeConfig;
SemaphoreHandle_t configLock = xSemaphoreCreateMutex();

#if defined(OTAA_DEVEUI) || defined(OTAA_APPEUI) || defined(OTAA_APPKEY)
#error "keyfiles/lorawan-keys.h is in the old LMIC format (LSB byte arrays). Convert it to the RadioLib format in keyfiles/lorawan-keys_example.h."
#endif

#ifndef WIFI_AP_SSID
#define WIFI_AP_SSID "LUDWIG"
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD "" // open access point
#endif
#ifndef WIFI_STA_SSID
#define WIFI_STA_SSID ""
#endif
#ifndef WIFI_STA_PASSWORD
#define WIFI_STA_PASSWORD ""
#endif
#ifndef WIFI_HOSTNAME
#define WIFI_HOSTNAME DEVICEID_DEFAULT
#endif
#ifndef WIFI_AP_CHANNEL
#define WIFI_AP_CHANNEL 6
#endif
#ifndef MQTT_PREFIX
#define MQTT_PREFIX "ludwig"
#endif
#ifndef MQTT_STATUS_INTERVAL_SECONDS
#define MQTT_STATUS_INTERVAL_SECONDS 30
#endif
#ifndef AUTH_USER
#define AUTH_USER "admin"
#endif
#ifndef AUTH_PASSWORD
#define AUTH_PASSWORD "" // none: web UI/API open until one is set (hashed on first boot otherwise)
#endif
#ifndef MQTT_AUTH
#define MQTT_AUTH false // broker open; true: clients need the admin user/password
#endif
// PBKDF2 iterations for new password hashes. 0 = measure this chip once and pick a count that
// takes ~AUTH_PBKDF2_TARGET_MS per login (logged on the serial console).
#ifndef AUTH_PBKDF2_ITERATIONS
#define AUTH_PBKDF2_ITERATIONS 0
#endif
#define AUTH_PBKDF2_TARGET_MS 250
#ifndef LORAWAN_LINK_CHECK_EVERY
#define LORAWAN_LINK_CHECK_EVERY 10
#endif
#ifndef LORAWAN_LINK_CHECK_MAX_FAILURES
#define LORAWAN_LINK_CHECK_MAX_FAILURES 3
#endif
#ifndef GPS_MIN_DISTANCE_M
#define GPS_MIN_DISTANCE_M 0 // off: gps payloads every interval
#endif
#ifndef GPS_MAX_SILENCE_SECONDS
#define GPS_MAX_SILENCE_SECONDS 3600
#endif
#ifndef LORAWAN_JOIN_EUI
#define LORAWAN_JOIN_EUI 0
#endif
#ifndef LORAWAN_DEV_EUI
#define LORAWAN_DEV_EUI 0
#endif
#ifndef LORAWAN_APP_KEY
#define LORAWAN_APP_KEY 0
#endif

static const char *NS = "config";

static String toHex(const uint8_t *b, size_t n)
{
    String s;
    char h[3];
    for (size_t i = 0; i < n; i++)
    {
        snprintf(h, sizeof(h), "%02X", b[i]);
        s += h;
    }
    return s;
}

static String euiToHex(uint64_t v)
{
    char h[17];
    snprintf(h, sizeof(h), "%08lX%08lX", (unsigned long)(v >> 32), (unsigned long)(v & 0xFFFFFFFF));
    return String(h);
}

// Accepts hex with optional separators (spaces, ':', '-'), as copied from the TTN console.
static bool parseHex(const char *in, uint8_t *out, size_t n)
{
    size_t got = 0;
    int hi = -1;
    for (const char *p = in; *p; p++)
    {
        char c = *p;
        if (c == ' ' || c == ':' || c == '-')
            continue;
        if (c == '0' && (p[1] == 'x' || p[1] == 'X'))
        {
            p++;
            continue;
        }
        int v = isdigit(c) ? c - '0' : (isxdigit(c) ? (toupper(c) - 'A' + 10) : -1);
        if (v < 0 || got >= n)
            return false;
        if (hi < 0)
            hi = v;
        else
        {
            out[got++] = (hi << 4) | v;
            hi = -1;
        }
    }
    return got == n && hi < 0;
}

// ---- secrets ----

static uint32_t pbkdf2Iterations()
{
    static uint32_t iterations = AUTH_PBKDF2_ITERATIONS;
    if (iterations)
        return iterations;
    const uint32_t probe = 1000;
    uint8_t salt[AUTH_SALT_LEN] = {0}, out[AUTH_HASH_LEN];
    int64_t t0 = esp_timer_get_time();
    authPbkdf2Sha256((const uint8_t *)"calibration", 11, salt, sizeof(salt), probe, out, sizeof(out));
    int64_t us = esp_timer_get_time() - t0;
    uint32_t n = us > 0 ? (uint32_t)(probe * AUTH_PBKDF2_TARGET_MS * 1000LL / us) : probe;
    n = n / 1000 * 1000;
    iterations = n < 1000 ? 1000 : (n > 100000 ? 100000 : n);
    Serial.printf("auth: PBKDF2-HMAC-SHA256 takes %lu us per 1000 iterations, using %lu (~%lu ms per login)\n",
                  (unsigned long)us, (unsigned long)iterations, (unsigned long)(us * iterations / probe / 1000));
    return iterations;
}

static bool hashPassword(const String &password, String &record)
{
    uint8_t salt[AUTH_SALT_LEN];
    char buf[AUTH_RECORD_MAX];
    esp_fill_random(salt, sizeof(salt));
    if (!authHashCreate(password.c_str(), salt, sizeof(salt), pbkdf2Iterations(), buf, sizeof(buf)))
        return false;
    record = buf;
    return true;
}

// Credentials that passed PBKDF2 once, as HMAC-SHA256(random per-boot key, user NUL password):
// later checks of the same pair (every MQTT connect, every HTTP Basic request) are fast. Cleared
// when the user or password changes. Guarded by configLock.
static const int VERIFIED_SLOTS = 4;
static uint8_t verifiedKey[32];
static bool verifiedKeySet = false;
static uint8_t verified[VERIFIED_SLOTS][32];
static int verifiedCount = 0, verifiedNext = 0;
static uint32_t authGeneration = 0;

static void credentialTag(const char *user, const char *password, uint8_t out[32])
{
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
    mbedtls_md_hmac_starts(&ctx, verifiedKey, sizeof(verifiedKey));
    mbedtls_md_hmac_update(&ctx, (const uint8_t *)user, strlen(user) + 1); // with the NUL as separator
    mbedtls_md_hmac_update(&ctx, (const uint8_t *)password, strlen(password));
    mbedtls_md_hmac_finish(&ctx, out);
    mbedtls_md_free(&ctx);
}

void loadConfig()
{
    // Compile-time defaults
    nodeConfig.apSsid = WIFI_AP_SSID;
    nodeConfig.apPassword = WIFI_PASSWORD;
    nodeConfig.staSsid = WIFI_STA_SSID;
    nodeConfig.staPassword = WIFI_STA_PASSWORD;
    nodeConfig.hostname = WIFI_HOSTNAME;
    nodeConfig.apChannel = WIFI_AP_CHANNEL;
    nodeConfig.linkCheckEvery = LORAWAN_LINK_CHECK_EVERY;
    nodeConfig.linkCheckMaxFail = LORAWAN_LINK_CHECK_MAX_FAILURES;
    nodeConfig.mqttPrefix = MQTT_PREFIX;
    nodeConfig.statusIntervalS = MQTT_STATUS_INTERVAL_SECONDS;
    nodeConfig.authUser = AUTH_USER;
    nodeConfig.authHash = "";
    nodeConfig.mqttAuth = MQTT_AUTH;
    nodeConfig.gpsMinDistanceM = GPS_MIN_DISTANCE_M;
    nodeConfig.gpsMaxSilenceS = GPS_MAX_SILENCE_SECONDS;
    nodeConfig.joinEui = LORAWAN_JOIN_EUI;
    nodeConfig.devEui = LORAWAN_DEV_EUI;
    const uint8_t appKey[16] = {LORAWAN_APP_KEY};
    memcpy(nodeConfig.appKey, appKey, 16);
#ifdef LORAWAN_NWK_KEY
    const uint8_t nwkKey[16] = {LORAWAN_NWK_KEY};
    memcpy(nodeConfig.nwkKey, nwkKey, 16);
    nodeConfig.hasNwkKey = true;
#else
    memset(nodeConfig.nwkKey, 0, 16);
    nodeConfig.hasNwkKey = false;
#endif
    nodeConfig.uplinkIntervalS = DO_WORK_INTERVAL_SECONDS;
    nodeConfig.adr = LORAWAN_ADR;
    nodeConfig.singleChannel = LORAWAN_SINGLE_CHANNEL;

    // Saved overrides
    Preferences p;
    if (!p.begin(NS, false)) // read-write: also creates the namespace on a fresh device
        return;
    if (p.isKey("ap_ssid"))
        nodeConfig.apSsid = p.getString("ap_ssid");
    if (p.isKey("ap_pw"))
        nodeConfig.apPassword = p.getString("ap_pw");
    if (p.isKey("sta_ssid"))
        nodeConfig.staSsid = p.getString("sta_ssid");
    if (p.isKey("sta_pw"))
        nodeConfig.staPassword = p.getString("sta_pw");
    if (p.isKey("host"))
        nodeConfig.hostname = p.getString("host");
    if (p.isKey("join_eui"))
        nodeConfig.joinEui = p.getULong64("join_eui");
    if (p.isKey("dev_eui"))
        nodeConfig.devEui = p.getULong64("dev_eui");
    if (p.isKey("app_key") && p.getBytesLength("app_key") == 16)
        p.getBytes("app_key", nodeConfig.appKey, 16);
    if (p.isKey("nwk_set")) // explicit "LoRaWAN 1.0.x, no NwkKey" must override a compile-time key
    {
        nodeConfig.hasNwkKey = p.getBool("nwk_set") && p.isKey("nwk_key") && p.getBytesLength("nwk_key") == 16;
        if (nodeConfig.hasNwkKey)
            p.getBytes("nwk_key", nodeConfig.nwkKey, 16);
    }
    if (p.isKey("interval"))
        nodeConfig.uplinkIntervalS = p.getULong("interval");
    if (p.isKey("adr"))
        nodeConfig.adr = p.getBool("adr");
    if (p.isKey("single_ch"))
        nodeConfig.singleChannel = p.getBool("single_ch");
    if (p.isKey("lc_every"))
        nodeConfig.linkCheckEvery = p.getUShort("lc_every");
    if (p.isKey("lc_maxfail"))
        nodeConfig.linkCheckMaxFail = p.getUChar("lc_maxfail");
    if (p.isKey("ap_chan"))
        nodeConfig.apChannel = p.getUChar("ap_chan");
    if (p.isKey("mqtt_pfx"))
        nodeConfig.mqttPrefix = p.getString("mqtt_pfx");
    if (p.isKey("status_int"))
        nodeConfig.statusIntervalS = p.getULong("status_int");
    if (p.isKey("auth_user"))
        nodeConfig.authUser = p.getString("auth_user");
    if (p.isKey("mqtt_auth"))
        nodeConfig.mqttAuth = p.getBool("mqtt_auth");

    // A first-boot hash below needs a random salt before WiFi starts (esp_fill_random() is a true
    // RNG only with WiFi/BT on): use the bootloader's entropy source meanwhile (ESP-IDF
    // bootloader_random.h; must be off again before WiFi/ADC use).
    bootloader_random_enable();

    // Admin password: only the PBKDF2 record is stored ("auth_hash"). Without one, the plaintext
    // "auth_pw" of earlier firmware is migrated, else AUTH_PASSWORD (build flag/keyfile) is hashed.
    // An empty "auth_hash" means the password was removed in Settings: open access.
    if (p.isKey("auth_hash"))
    {
        String record = p.getString("auth_hash");
        if (record.length() == 0 || authHashValid(record.c_str()))
            nodeConfig.authHash = record;
        else
            Serial.println(F("auth: stored password hash is invalid, ignored (no password)"));
    }
    else
    {
        String plain = p.isKey("auth_pw") ? p.getString("auth_pw") : String();
        const char *from = "saved plaintext password";
        if (plain.length() == 0)
        {
            plain = AUTH_PASSWORD;
            from = "AUTH_PASSWORD";
        }
        if (plain.length() && hashPassword(plain, nodeConfig.authHash))
        {
            if (p.putString("auth_hash", nodeConfig.authHash) == nodeConfig.authHash.length())
                Serial.printf("auth: %s hashed and stored\n", from);
            else // still protected: it is hashed again at the next boot
                Serial.printf("auth: %s hashed, but storing the hash failed (NVS full?)\n", from);
        }
    }
    if (p.isKey("auth_pw"))
        p.remove("auth_pw"); // never keep the plaintext
    if (p.isKey("gps_mindist"))
        nodeConfig.gpsMinDistanceM = p.getULong("gps_mindist");
    if (p.isKey("gps_maxsil"))
        nodeConfig.gpsMaxSilenceS = p.getULong("gps_maxsil");
    bootloader_random_disable();
    p.end();
}

void configToJson(JsonObject out)
{
    JsonObject wifi = out.createNestedObject("wifi");
    wifi["apSsid"] = nodeConfig.apSsid;
    wifi["apPasswordSet"] = nodeConfig.apPassword.length() > 0;
    wifi["staSsid"] = nodeConfig.staSsid;
    wifi["staPasswordSet"] = nodeConfig.staPassword.length() > 0;
    wifi["hostname"] = nodeConfig.hostname;
    wifi["apChannel"] = nodeConfig.apChannel;

    JsonObject lora = out.createNestedObject("lora");
    lora["joinEui"] = euiToHex(nodeConfig.joinEui);
    lora["devEui"] = euiToHex(nodeConfig.devEui);
    lora["appKeySet"] = loraKeyIsSet(nodeConfig.appKey); // all zeros (example key file) = not set
    lora["nwkKeySet"] = nodeConfig.hasNwkKey && loraKeyIsSet(nodeConfig.nwkKey);
    lora["version"] = nodeConfig.hasNwkKey ? "1.1" : "1.0.x";
    lora["uplinkInterval"] = nodeConfig.uplinkIntervalS;
    lora["adr"] = nodeConfig.adr;
    lora["singleChannel"] = nodeConfig.singleChannel;
    lora["linkCheckEvery"] = nodeConfig.linkCheckEvery;
    lora["linkCheckMaxFailures"] = nodeConfig.linkCheckMaxFail;

    JsonObject mqtt = out.createNestedObject("mqtt");
    mqtt["prefix"] = nodeConfig.mqttPrefix;
    mqtt["statusInterval"] = nodeConfig.statusIntervalS;
    mqtt["auth"] = nodeConfig.mqttAuth && nodeConfig.authHash.length() > 0;

    JsonObject auth = out.createNestedObject("auth");
    auth["enabled"] = nodeConfig.authHash.length() > 0; // never the hash itself
    auth["user"] = nodeConfig.authUser;

    JsonObject gps = out.createNestedObject("gps");
    gps["minDistance"] = nodeConfig.gpsMinDistanceM;
    gps["maxSilence"] = nodeConfig.gpsMaxSilenceS;
}

bool authEnabled()
{
    xSemaphoreTake(configLock, portMAX_DELAY);
    bool on = nodeConfig.authHash.length() > 0;
    xSemaphoreGive(configLock);
    return on;
}

bool mqttAuthRequired()
{
    xSemaphoreTake(configLock, portMAX_DELAY);
    bool on = nodeConfig.mqttAuth && nodeConfig.authHash.length() > 0;
    xSemaphoreGive(configLock);
    return on;
}

bool checkCredentials(const char *user, const char *password)
{
    if (!user || !password)
        return false;
    xSemaphoreTake(configLock, portMAX_DELAY);
    if (!verifiedKeySet) // first use is after WiFi start: esp_fill_random() is a true RNG then
    {
        esp_fill_random(verifiedKey, sizeof(verifiedKey));
        verifiedKeySet = true;
    }
    String record = nodeConfig.authHash;
    bool userOk = nodeConfig.authUser == user; // the user name is not secret
    uint32_t generation = authGeneration;
    xSemaphoreGive(configLock);
    if (record.length() == 0 || !userOk)
        return false;

    uint8_t tag[32];
    bool cached = false;
    credentialTag(user, password, tag);
    xSemaphoreTake(configLock, portMAX_DELAY);
    for (int i = 0; i < verifiedCount && generation == authGeneration; i++)
        cached |= authEqual(tag, verified[i], sizeof(tag));
    xSemaphoreGive(configLock);
    if (cached)
        return true;

    // Slow path outside the lock: PBKDF2 (~AUTH_PBKDF2_TARGET_MS)
    if (!authHashVerify(password, record.c_str()))
        return false;
    xSemaphoreTake(configLock, portMAX_DELAY);
    if (generation == authGeneration)
    {
        memcpy(verified[verifiedNext], tag, sizeof(tag));
        verifiedNext = (verifiedNext + 1) % VERIFIED_SLOTS;
        if (verifiedCount < VERIFIED_SLOTS)
            verifiedCount++;
    }
    xSemaphoreGive(configLock);
    return true;
}

bool updateConfigFromJson(JsonObjectConst in, String &error, bool &rebootRequired, bool *storageError)
{
    bool unusedFlag = false;
    bool &storageFailed = storageError ? *storageError : unusedFlag;
    storageFailed = false;
    NodeConfig next = nodeConfig;
    bool wifiChanged = false, loraChanged = false, networkChanged = false;

    JsonObjectConst wifi = in["wifi"];
    if (!wifi.isNull())
    {
        if (wifi.containsKey("apSsid"))
        {
            String v = wifi["apSsid"].as<String>();
            if (v.length() < 1 || v.length() > 32)
                return error = "apSsid: 1-32 characters", false;
            wifiChanged |= v != next.apSsid;
            next.apSsid = v;
        }
        if (wifi.containsKey("apPassword") && wifi["apPassword"].as<String>().length() > 0)
        {
            String v = wifi["apPassword"].as<String>();
            if (v.length() < 8 || v.length() > 63)
                return error = "apPassword: 8-63 characters", false;
            wifiChanged = true;
            next.apPassword = v;
        }
        if (wifi["apOpen"] == true)
        {
            wifiChanged |= next.apPassword.length() > 0;
            next.apPassword = "";
        }
        if (wifi.containsKey("staSsid"))
        {
            String v = wifi["staSsid"].as<String>();
            if (v.length() > 32)
                return error = "staSsid: max 32 characters", false;
            wifiChanged |= v != next.staSsid;
            next.staSsid = v;
        }
        if (wifi.containsKey("staPassword") && wifi["staPassword"].as<String>().length() > 0)
        {
            next.staPassword = wifi["staPassword"].as<String>();
            wifiChanged = true;
        }
        if (wifi.containsKey("hostname"))
        {
            String v = wifi["hostname"].as<String>();
            if (v.length() < 1 || v.length() > 32)
                return error = "hostname: 1-32 characters", false;
            wifiChanged |= v != next.hostname;
            next.hostname = v;
        }
        if (wifi.containsKey("apChannel"))
        {
            int v = wifi["apChannel"] | 0;
            if (v < 1 || v > 11)
                return error = "apChannel: 1-11", false;
            wifiChanged |= v != next.apChannel;
            next.apChannel = v;
        }
    }

    JsonObjectConst mqtt = in["mqtt"];
    if (!mqtt.isNull())
    {
        if (mqtt.containsKey("prefix"))
        {
            String v = mqtt["prefix"].as<String>();
            if (v.length() < 1 || v.length() > 32 || v.indexOf('#') >= 0 || v.indexOf('+') >= 0 || v.startsWith("/") || v.endsWith("/"))
                return error = "mqtt.prefix: 1-32 characters, no '#', '+' or leading/trailing '/'", false;
            next.mqttPrefix = v;
        }
        if (mqtt.containsKey("statusInterval"))
        {
            uint32_t v = mqtt["statusInterval"] | 0;
            if (v != 0 && (v < 5 || v > 86400))
                return error = "mqtt.statusInterval: 0 (off) or 5-86400 s", false;
            next.statusIntervalS = v;
        }
    }

    JsonObjectConst auth = in["auth"];
    if (!auth.isNull())
    {
        if (auth.containsKey("user"))
        {
            String v = auth["user"].as<String>();
            if (v.length() < 1 || v.length() > 32 || v.indexOf(':') >= 0)
                return error = "auth.user: 1-32 characters, no ':'", false;
            next.authUser = v;
        }
        if (auth.containsKey("password") && auth["password"].as<String>().length() > 0)
        {
            String v = auth["password"].as<String>();
            if (v.length() < 8 || v.length() > 64)
                return error = "auth.password: 8-64 characters", false;
            if (!hashPassword(v, next.authHash))
                return error = "auth.password: hashing failed", false;
        }
        if (auth["disable"] == true)
            next.authHash = ""; // open access again
    }
    // MQTT login uses the admin user/password, so it needs one (removing it opens the broker).
    if (mqtt["auth"] == true && next.authHash.length() == 0)
        return error = "mqtt.auth: set an admin password first", false;
    if (mqtt.containsKey("auth"))
        next.mqttAuth = mqtt["auth"] | false;
    if (next.authHash.length() == 0)
        next.mqttAuth = false;

    JsonObjectConst gps = in["gps"];
    if (!gps.isNull())
    {
        if (gps.containsKey("minDistance"))
        {
            long v = gps["minDistance"] | -1L;
            if (v != 0 && (v < 10 || v > 100000))
                return error = "gps.minDistance: 0 (off) or 10-100000 m", false;
            next.gpsMinDistanceM = v;
        }
        if (gps.containsKey("maxSilence"))
        {
            long v = gps["maxSilence"] | -1L;
            if (v != 0 && (v < 60 || v > 86400))
                return error = "gps.maxSilence: 0 (never) or 60-86400 s", false;
            next.gpsMaxSilenceS = v;
        }
    }

    JsonObjectConst lora = in["lora"];
    if (!lora.isNull())
    {
        uint8_t buf[16];
        if (lora.containsKey("joinEui"))
        {
            if (!parseHex(lora["joinEui"] | "", buf, 8))
                return error = "joinEui: 16 hex digits", false;
            uint64_t v = 0;
            for (int i = 0; i < 8; i++)
                v = (v << 8) | buf[i];
            loraChanged |= v != next.joinEui;
            next.joinEui = v;
        }
        if (lora.containsKey("devEui"))
        {
            if (!parseHex(lora["devEui"] | "", buf, 8))
                return error = "devEui: 16 hex digits", false;
            uint64_t v = 0;
            for (int i = 0; i < 8; i++)
                v = (v << 8) | buf[i];
            loraChanged |= v != next.devEui;
            next.devEui = v;
        }
        if (lora.containsKey("appKey") && strlen(lora["appKey"] | "") > 0)
        {
            if (!parseHex(lora["appKey"], buf, 16))
                return error = "appKey: 32 hex digits", false;
            loraChanged |= memcmp(buf, next.appKey, 16) != 0;
            memcpy(next.appKey, buf, 16);
        }
        if (lora.containsKey("nwkKey") && strlen(lora["nwkKey"] | "") > 0)
        {
            if (!parseHex(lora["nwkKey"], buf, 16))
                return error = "nwkKey: 32 hex digits", false;
            loraChanged |= !next.hasNwkKey || memcmp(buf, next.nwkKey, 16) != 0;
            memcpy(next.nwkKey, buf, 16);
            next.hasNwkKey = true;
        }
        if (lora["clearNwkKey"] == true)
        {
            loraChanged |= next.hasNwkKey;
            next.hasNwkKey = false;
        }
        if (lora.containsKey("uplinkInterval"))
        {
            uint32_t v = lora["uplinkInterval"] | 0;
            if (v < 30 || v > 86400)
                return error = "uplinkInterval: 30-86400 s", false;
            next.uplinkIntervalS = v;
        }
        if (lora.containsKey("adr"))
            next.adr = lora["adr"] | true;
        if (lora.containsKey("singleChannel"))
        {
            bool v = lora["singleChannel"] | false;
            networkChanged |= v != next.singleChannel; // same keys, another network: new join
            next.singleChannel = v;
        }
        if (lora.containsKey("linkCheckEvery"))
        {
            int v = lora["linkCheckEvery"] | -1;
            if (v < 0 || v > 1000)
                return error = "lora.linkCheckEvery: 0 (off) - 1000 uplinks", false;
            next.linkCheckEvery = v;
        }
        if (lora.containsKey("linkCheckMaxFailures"))
        {
            int v = lora["linkCheckMaxFailures"] | 0;
            if (v < 1 || v > 20)
                return error = "lora.linkCheckMaxFailures: 1-20", false;
            next.linkCheckMaxFail = v;
        }
    }

    Preferences p;
    if (!p.begin(NS, false))
        return error = "NVS not available", false;
    // Every write is checked: with the settings storage full a put fails, and a setting that
    // was not stored must not be reported as saved (it would be gone after the next reboot).
    const char *failed = nullptr;
    auto wrote = [&failed](const char *key, bool ok)
    {
        if (!ok && !failed)
            failed = key;
    };
    auto putText = [&p, &wrote](const char *key, const String &v)
    {
        size_t n = p.putString(key, v); // 0 = failed, or an empty string was stored
        wrote(key, n == v.length() && (n > 0 || p.getString(key, "?").length() == 0));
    };
    putText("ap_ssid", next.apSsid);
    putText("ap_pw", next.apPassword);
    putText("sta_ssid", next.staSsid);
    putText("sta_pw", next.staPassword);
    putText("host", next.hostname);
    wrote("join_eui", p.putULong64("join_eui", next.joinEui));
    wrote("dev_eui", p.putULong64("dev_eui", next.devEui));
    wrote("app_key", p.putBytes("app_key", next.appKey, 16) == 16);
    wrote("nwk_set", p.putBool("nwk_set", next.hasNwkKey));
    if (next.hasNwkKey)
        wrote("nwk_key", p.putBytes("nwk_key", next.nwkKey, 16) == 16);
    else if (p.isKey("nwk_key"))
        wrote("nwk_key", p.remove("nwk_key"));
    wrote("interval", p.putULong("interval", next.uplinkIntervalS));
    wrote("adr", p.putBool("adr", next.adr));
    wrote("single_ch", p.putBool("single_ch", next.singleChannel));
    wrote("lc_every", p.putUShort("lc_every", next.linkCheckEvery));
    wrote("lc_maxfail", p.putUChar("lc_maxfail", next.linkCheckMaxFail));
    wrote("ap_chan", p.putUChar("ap_chan", next.apChannel));
    putText("mqtt_pfx", next.mqttPrefix);
    wrote("status_int", p.putULong("status_int", next.statusIntervalS));
    wrote("mqtt_auth", p.putBool("mqtt_auth", next.mqttAuth));
    putText("auth_user", next.authUser);
    putText("auth_hash", next.authHash);
    wrote("gps_mindist", p.putULong("gps_mindist", next.gpsMinDistanceM));
    wrote("gps_maxsil", p.putULong("gps_maxsil", next.gpsMaxSilenceS));
    p.end();
    if (failed)
    {
        // The settings in use stay as they were. Keys written before the failing one are
        // already in flash: the reply says so instead of claiming all or nothing.
        Serial.printf("Config: NOT saved completely, writing '%s' to NVS failed (storage full?)\n", failed);
        error = String("settings storage (NVS) write failed at '") + failed +
                "': settings not saved completely, the running settings are unchanged";
        storageFailed = true;
        return false;
    }

    if (loraChanged)
        clearLoraPersistence(); // different device: old session/nonces are meaningless
    else if (networkChanged)
        clearLoraPersistence(true); // keep the DevNonce counter: the server remembers used nonces

    bool authChanged = next.authUser != nodeConfig.authUser || next.authHash != nodeConfig.authHash;
    xSemaphoreTake(configLock, portMAX_DELAY);
    nodeConfig = next;
    if (authChanged)
    {
        authGeneration++;
        verifiedCount = 0;
    }
    xSemaphoreGive(configLock);
    if (authChanged)
        applyAuthConfig(); // web.cpp: log out all browser sessions
    rebootRequired = wifiChanged || loraChanged || networkChanged;
    return true;
}
