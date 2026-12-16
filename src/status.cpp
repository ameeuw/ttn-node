#include "status.h"
#include "esp_ota_ops.h"

TaskHandle_t StatusTask = NULL;

static const time_t TIME_VALID_AFTER = 1609459200; // 2021-01-01: anything earlier means "not set"

bool deviceTimeValid() { return now() >= TIME_VALID_AFTER; }
time_t deviceTimeOrZero() { return deviceTimeValid() ? now() : 0; }

void addTime(JsonObject o, const char *key, time_t t)
{
    if (t)
        o[key] = (uint32_t)t; // fits until 2106
    else
        o[key] = nullptr;
}

void addEnvelope(JsonObject o)
{
    addTime(o, "time", deviceTimeOrZero());
    o["uptimeMs"] = millis();
}

void linkMessageJson(JsonObject o, uint8_t fPort, const uint8_t *data, size_t length, uint32_t uptimeMs, time_t time)
{
    o["fPort"] = fPort;
    JsonArray bytes = o.createNestedArray("bytes");
    for (size_t i = 0; i < length; i++)
        bytes.add(data[i]);
    o["uptimeMs"] = uptimeMs;
    addTime(o, "time", time);
}

static void stampJson(JsonObject parent, const char *key, uint32_t uptimeMs, time_t time)
{
    if (!uptimeMs)
    {
        parent[key] = nullptr;
        return;
    }
    JsonObject o = parent.createNestedObject(key);
    o["uptimeMs"] = uptimeMs;
    addTime(o, "time", time);
}

// ---------------------------------------------------------------------------
void loraStatusJson(JsonObject out)
{
    LoraStats st = getLoraStats();
    out["running"] = RadioLibTask != NULL;
    out["joined"] = st.joined;
    // joined | joining | waiting_for_keys (nothing is transmitted until keys are saved and the
    // board is rebooted) | off (no radio, or it failed)
    out["state"] = st.joined ? "joined" : RadioLibTask != NULL ? "joining" : loraWaitingForKeys() ? "waiting_for_keys" : "off";
    LoraKeys configured = loraConfiguredKeys(); // the settings as saved now
    JsonObject keys = out.createNestedObject("keys");
    keys["ready"] = loraMayTransmit(configured);
    keys["missing"] = loraKeysMissing(configured); // devEui | appKey | nwkKey | ..., null if ready
    keys["rebootToJoin"] = loraWaitingForKeys() && loraMayTransmit(configured);
    if (st.joined)
    {
        char addr[9];
        snprintf(addr, sizeof(addr), "%08lX", (unsigned long)st.devAddr);
        out["devAddr"] = addr;
        out["dataRate"] = st.dataRate;
    }
    else
    {
        out["devAddr"] = nullptr;
        out["dataRate"] = nullptr;
    }
    JsonObject fcnt = out.createNestedObject("fCnt");
    fcnt["up"] = st.fCntUp;
    fcnt["down"] = st.fCntDown;
    out["joinAttempts"] = st.joinAttempts;
    out["lastState"] = st.lastState;

    stampJson(out, "lastUplink", st.lastUplinkMs, st.lastUplinkTime);
    if (st.lastDownlinkMs)
    {
        stampJson(out, "lastDownlink", st.lastDownlinkMs, st.lastDownlinkTime);
        out["lastDownlink"]["rssi"] = st.lastRssi;
        out["lastDownlink"]["snr"] = st.lastSnr;
    }
    else
        out["lastDownlink"] = nullptr;

    JsonObject lc = out.createNestedObject("linkCheck");
    lc["every"] = nodeConfig.linkCheckEvery; // 0 = off
    lc["failures"] = st.linkFailures;
    lc["uplinksSinceCheck"] = st.uplinksSinceCheck;
    if (st.linkCheckMs)
    {
        JsonObject last = lc.createNestedObject("last");
        last["margin"] = st.linkMargin;
        last["gateways"] = st.linkGateways;
        last["uptimeMs"] = st.linkCheckMs;
        addTime(last, "time", st.linkCheckTime);
    }
    else
        lc["last"] = nullptr;

    JsonObject queue = out.createNestedObject("queue");
    queue["uplink"] = uxQueueMessagesWaiting(uplinkQueue);
    queue["downlink"] = uxQueueMessagesWaiting(downlinkQueue);

    JsonObject duty = out.createNestedObject("dutyCycle");
    duty["msPerHour"] = st.dutyCycle; // airtime budget; 0 = no limit in this region
    duty["lastAirtimeMs"] = st.lastAirtimeMs;
    duty["waitMs"] = remainingMs(st.dutyWaitMs, st.dutyWaitAtMs, millis()); // until the next uplink is allowed

    JsonObject retry = out.createNestedObject("retry");
    retry["maxRetries"] = LORAWAN_UPLINK_RETRIES; // 0 = off
    retry["maxAgeS"] = LORAWAN_UPLINK_RETRY_MAX_AGE_SECONDS;
    retry["pending"] = st.retryPending;
    retry["queued"] = st.retry.queued;
    retry["retried"] = st.retry.retried;
    retry["succeeded"] = st.retry.succeeded;
    retry["superseded"] = st.retry.superseded;
    retry["dropped"] = st.retry.dropped;

    getLoraEventsJson(out.createNestedArray("events"));
}

static const char *resetReasonName(esp_reset_reason_t r)
{
    switch (r)
    {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external-pin";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt-watchdog";
    case ESP_RST_TASK_WDT: return "task-watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep-sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse";
    case ESP_RST_PWR_GLITCH: return "power-glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu-lockup";
    default: return "unknown";
    }
}

static const char *wakeupName(esp_sleep_wakeup_cause_t c)
{
    switch (c)
    {
    case ESP_SLEEP_WAKEUP_UNDEFINED: return nullptr; // not a wake-up from sleep
    case ESP_SLEEP_WAKEUP_EXT0: return "ext0";
    case ESP_SLEEP_WAKEUP_EXT1: return "ext1";
    case ESP_SLEEP_WAKEUP_TIMER: return "timer";
    case ESP_SLEEP_WAKEUP_TOUCHPAD: return "touchpad";
    case ESP_SLEEP_WAKEUP_ULP: return "ulp";
    case ESP_SLEEP_WAKEUP_GPIO: return "gpio";
    case ESP_SLEEP_WAKEUP_UART: return "uart";
    default: return "other";
    }
}

void systemStatusJson(JsonObject out)
{
    esp_chip_info_t info;
    esp_chip_info(&info);
    JsonObject chip = out.createNestedObject("chip");
    chip["model"] = ESP.getChipModel();
    chip["revision"] = ESP.getChipRevision();
    chip["cores"] = info.cores;
    chip["cpuMHz"] = getCpuFrequencyMhz();
    JsonObject features = chip.createNestedObject("features");
    features["wifi"] = (info.features & CHIP_FEATURE_WIFI_BGN) != 0;
    features["bt"] = (info.features & CHIP_FEATURE_BT) != 0;
    features["ble"] = (info.features & CHIP_FEATURE_BLE) != 0;
    features["psram"] = ESP.getPsramSize() > 0; // embedded or external, as actually usable

    JsonObject mem = out.createNestedObject("memory");
    JsonObject heap = mem.createNestedObject("heap"); // internal RAM only
    heap["size"] = ESP.getHeapSize();
    heap["free"] = ESP.getFreeHeap();
    heap["minFree"] = ESP.getMinFreeHeap();
    if (ESP.getPsramSize() > 0)
    {
        JsonObject psram = mem.createNestedObject("psram");
        psram["size"] = ESP.getPsramSize();
        psram["free"] = ESP.getFreePsram();
    }
    else
        mem["psram"] = nullptr;
    const esp_partition_t *app = esp_ota_get_running_partition();
    JsonObject appj = mem.createNestedObject("app");
    appj["size"] = app ? app->size : 0;
    appj["used"] = ESP.getSketchSize();
    JsonObject fs = mem.createNestedObject("fs");
    fs["size"] = LittleFS.totalBytes();
    fs["used"] = LittleFS.usedBytes();
    JsonObject flash = mem.createNestedObject("flash");
    flash["size"] = ESP.getFlashChipSize();
    flash["speedMHz"] = ESP.getFlashChipSpeed() / 1000000;

    JsonObject wifi = out.createNestedObject("wifi");
    wifi["mac"] = WiFi.macAddress();
    xSemaphoreTake(configLock, portMAX_DELAY);
    wifi["hostname"] = nodeConfig.hostname;
    String apSsid = nodeConfig.apSsid, staSsid = nodeConfig.staSsid;
    xSemaphoreGive(configLock);
    JsonObject ap = wifi.createNestedObject("ap");
    ap["ssid"] = apSsid;
    ap["ip"] = WiFi.softAPIP().toString();
    ap["channel"] = WiFi.channel();
    ap["clients"] = WiFi.softAPgetStationNum();
    if (staSsid.length())
    {
        JsonObject sta = wifi.createNestedObject("sta");
        bool up = WiFi.status() == WL_CONNECTED;
        sta["ssid"] = staSsid;
        sta["connected"] = up;
        if (up)
        {
            sta["ip"] = WiFi.localIP().toString();
            sta["rssi"] = WiFi.RSSI();
        }
        else
        {
            sta["ip"] = nullptr;
            sta["rssi"] = nullptr;
        }
    }
    else
        wifi["sta"] = nullptr; // station mode off

    JsonObject reset = out.createNestedObject("reset");
    reset["reason"] = resetReasonName(esp_reset_reason());
    const char *wake = wakeupName(esp_sleep_get_wakeup_cause());
    if (wake)
        reset["wakeup"] = wake;
    else
        reset["wakeup"] = nullptr;
}

void tasksStatusJson(JsonArray out)
{
#ifdef HAS_GPS
    TaskHandle_t gpsTask = gpsTaskHandle();
#else
    TaskHandle_t gpsTask = NULL;
#endif
    for (TaskHandle_t task : {StatusTask, MqttTask, RadioLibTask, HandleDownlinkMsgTask, gpsTask})
    {
        if (task == NULL)
            continue; // e.g. LoRaWAN disabled (board without radio, or radio init failed)
        JsonObject t = out.createNestedObject();
        t["name"] = (char *)pcTaskGetName(task); // copied
        t["stackFree"] = uxTaskGetStackHighWaterMark(task);
        t["priority"] = uxTaskPriorityGet(task);
    }
}

void registryStatusJson(JsonObject out)
{
    xSemaphoreTake(registryLock, portMAX_DELAY);
    for (auto reg : {std::make_pair("clients", &clientRegistry), std::make_pair("tasmota", &tasmotaRegistry)})
    {
        JsonArray arr = out.createNestedArray(reg.first);
        for (auto const &pair : *reg.second)
        {
            JsonObject n = arr.createNestedObject();
            n["mac"] = pair.first;
            n["hostname"] = pair.second.hostname;
            n["ip"] = pair.second.ip;
            n["topic"] = pair.second.topic;
        }
    }
    xSemaphoreGive(registryLock);
}

static void nullableNumber(JsonObject o, const char *key, double v, int decimals)
{
    if (isnan(v))
        o[key] = nullptr;
    else
        o[key] = serialized(String(v, decimals));
}

void gpsStatusJson(JsonObject parent)
{
#ifdef HAS_GPS
    GpsStatus g = getGpsStatus();
    JsonObject o = parent.createNestedObject("gps");
    o["present"] = g.present;
    o["fix"] = g.fix;
    if (g.lastFixMs)
    {
        // last known position (current one if fix == true)
        JsonObject pos = o.createNestedObject("position");
        pos["lat"] = serialized(String(g.lat, 6));
        pos["lng"] = serialized(String(g.lng, 6));
        nullableNumber(pos, "altM", g.altM, 1);
        nullableNumber(pos, "speedKmh", g.speedKmh, 1);
        nullableNumber(pos, "courseDeg", g.courseDeg, 0);
        pos["uptimeMs"] = g.lastFixMs;
        addTime(pos, "time", g.lastFixTime);
    }
    else
        o["position"] = nullptr;
    // last position sent in a gps payload; distanceM = from there to the last known position
    GpsSentPosition s = gpsSentPosition();
    if (s.valid)
    {
        JsonObject last = o.createNestedObject("lastSent");
        last["lat"] = serialized(String(s.lat, 6));
        last["lng"] = serialized(String(s.lng, 6));
        last["uptimeMs"] = s.ms;
        addTime(last, "time", s.time);
        if (g.lastFixMs)
            last["distanceM"] = serialized(String(gpsDistanceM(s.lat, s.lng, g.lat, g.lng), 0));
        else
            last["distanceM"] = nullptr;
    }
    else
        o["lastSent"] = nullptr;
    o["satellites"] = g.satellites;
    nullableNumber(o, "hdop", g.hdop, 2);
    o["clockSynced"] = g.clockSynced;
    JsonObject nmea = o.createNestedObject("nmea");
    nmea["chars"] = g.charsProcessed;
    nmea["sentencesWithFix"] = g.sentencesWithFix;
    nmea["failedChecksums"] = g.failedChecksums;
#else
    parent["gps"] = nullptr;
#endif
}

void fullStatusJson(JsonObject out)
{
    addEnvelope(out);
    loraStatusJson(out.createNestedObject("lora"));
    gpsStatusJson(out);
    powerStatusJson(out);
    systemStatusJson(out.createNestedObject("system"));
    payloadsStatusJson(out);
    tasksStatusJson(out.createNestedArray("tasks"));
    registryStatusJson(out.createNestedObject("registry"));
}
