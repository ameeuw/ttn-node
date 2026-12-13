#include "config.h"
#include <Preferences.h>

NodeConfig nodeConfig;
SemaphoreHandle_t configLock = xSemaphoreCreateMutex();

#if defined(OTAA_DEVEUI) || defined(OTAA_APPEUI) || defined(OTAA_APPKEY)
#error "keyfiles/lorawan-keys.h is in the old LMIC format (LSB byte arrays). Convert it to the RadioLib format in keyfiles/lorawan-keys_example.h."
#endif

#ifndef WIFI_AP_SSID
#define WIFI_AP_SSID "LUDWIG"
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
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
#define AUTH_PASSWORD "" // authentication off
#endif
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
    nodeConfig.authPassword = AUTH_PASSWORD;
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
    if (p.isKey("auth_pw"))
        nodeConfig.authPassword = p.getString("auth_pw");
    if (p.isKey("gps_mindist"))
        nodeConfig.gpsMinDistanceM = p.getULong("gps_mindist");
    if (p.isKey("gps_maxsil"))
        nodeConfig.gpsMaxSilenceS = p.getULong("gps_maxsil");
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
    lora["appKeySet"] = true;
    lora["nwkKeySet"] = nodeConfig.hasNwkKey;
    lora["version"] = nodeConfig.hasNwkKey ? "1.1" : "1.0.x";
    lora["uplinkInterval"] = nodeConfig.uplinkIntervalS;
    lora["adr"] = nodeConfig.adr;
    lora["linkCheckEvery"] = nodeConfig.linkCheckEvery;
    lora["linkCheckMaxFailures"] = nodeConfig.linkCheckMaxFail;

    JsonObject mqtt = out.createNestedObject("mqtt");
    mqtt["prefix"] = nodeConfig.mqttPrefix;
    mqtt["statusInterval"] = nodeConfig.statusIntervalS;

    JsonObject auth = out.createNestedObject("auth");
    auth["enabled"] = nodeConfig.authPassword.length() > 0;
    auth["user"] = nodeConfig.authUser;

    JsonObject gps = out.createNestedObject("gps");
    gps["minDistance"] = nodeConfig.gpsMinDistanceM;
    gps["maxSilence"] = nodeConfig.gpsMaxSilenceS;
}

bool authEnabled()
{
    xSemaphoreTake(configLock, portMAX_DELAY);
    bool on = nodeConfig.authPassword.length() > 0;
    xSemaphoreGive(configLock);
    return on;
}

bool checkCredentials(const char *user, const char *password)
{
    xSemaphoreTake(configLock, portMAX_DELAY);
    bool ok = nodeConfig.authPassword.length() == 0 ||
              (user && password && nodeConfig.authUser == user && nodeConfig.authPassword == password);
    xSemaphoreGive(configLock);
    return ok;
}

bool updateConfigFromJson(JsonObjectConst in, String &error, bool &rebootRequired)
{
    NodeConfig next = nodeConfig;
    bool wifiChanged = false, loraChanged = false;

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
            next.authPassword = v;
        }
        if (auth["disable"] == true)
            next.authPassword = "";
    }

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
    p.putString("ap_ssid", next.apSsid);
    p.putString("ap_pw", next.apPassword);
    p.putString("sta_ssid", next.staSsid);
    p.putString("sta_pw", next.staPassword);
    p.putString("host", next.hostname);
    p.putULong64("join_eui", next.joinEui);
    p.putULong64("dev_eui", next.devEui);
    p.putBytes("app_key", next.appKey, 16);
    p.putBool("nwk_set", next.hasNwkKey);
    if (next.hasNwkKey)
        p.putBytes("nwk_key", next.nwkKey, 16);
    else
        p.remove("nwk_key");
    p.putULong("interval", next.uplinkIntervalS);
    p.putBool("adr", next.adr);
    p.putUShort("lc_every", next.linkCheckEvery);
    p.putUChar("lc_maxfail", next.linkCheckMaxFail);
    p.putUChar("ap_chan", next.apChannel);
    p.putString("mqtt_pfx", next.mqttPrefix);
    p.putULong("status_int", next.statusIntervalS);
    p.putString("auth_user", next.authUser);
    p.putString("auth_pw", next.authPassword);
    p.putULong("gps_mindist", next.gpsMinDistanceM);
    p.putULong("gps_maxsil", next.gpsMaxSilenceS);
    p.end();

    if (loraChanged)
        clearLoraPersistence(); // different device: old session/nonces are meaningless

    xSemaphoreTake(configLock, portMAX_DELAY);
    nodeConfig = next;
    xSemaphoreGive(configLock);
    applyAuthConfig(); // web.cpp: HTTP middleware follows the new credentials immediately
    rebootRequired = wifiChanged || loraChanged;
    return true;
}
