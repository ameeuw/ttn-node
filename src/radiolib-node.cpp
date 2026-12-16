#include "radiolib-node.h"
#include "config.h"
#include <Preferences.h>

// radio: set by boardInit(InitType::Hardware) (src/boards/<name>/board.cpp).
PhysicalLayer *radio = nullptr;
Node *node = nullptr;

#ifdef USE_SERIAL
SerialPort_t &serial = Serial;
#endif
#ifdef USE_LED
EasyLed led(BOARD_LED_PIN, BOARD_LED_ACTIVE_LEVEL);
#endif

volatile bool joined = false;
TaskHandle_t RadioLibTask = NULL;

// downlinkQueue: LoRaWAN task -> handleDownlinkMsgTask (radiolib-helpers.cpp)
QueueHandle_t downlinkQueue = xQueueCreate(10, sizeof(struct linkMessage *));

static LoraStats stats = {};
static portMUX_TYPE statsMux = portMUX_INITIALIZER_UNLOCKED;
static Preferences store;
static bool sessionRestorePending = false; // loadBuffers() accepted a saved session

static_assert(PAYLOAD_MAX_BYTES <= UPLINK_RETRY_MAX_BYTES, "a payload must fit a retry slot");
static UplinkRetry<LORAWAN_UPLINK_RETRY_SLOTS> uplinkRetry({LORAWAN_UPLINK_RETRIES,
                                                           LORAWAN_UPLINK_RETRY_BACKOFF_SECONDS * 1000UL,
                                                           LORAWAN_UPLINK_RETRY_MAX_BACKOFF_SECONDS * 1000UL,
                                                           LORAWAN_UPLINK_RETRY_MAX_AGE_SECONDS * 1000UL});

static const char *PERSIST_NS = "ttn-node"; // own NVS namespace: keeps other firmwares' nonces intact
static volatile bool rejoinRequested = false;

// OTAA credentials come from nodeConfig (config.cpp). ABP stays compile-time only.
#ifndef OTAA_ACTIVATION
static const uint32_t devAddr = ABP_DEVADDR;
static const uint8_t nwkSKey[16] = {ABP_NWKSKEY};
static const uint8_t appSKey[16] = {ABP_APPSKEY};
#endif

// ---------------------------------------------------------------------------
// Event log (last LORA_EVENT_LOG entries, read by the web UI)
// ---------------------------------------------------------------------------
#define LORA_EVENT_LOG 20
struct LoraEvent
{
    uint32_t ms;
    time_t time; // UTC, 0 = clock not set
    char name[24];
    int16_t state;
};
static LoraEvent eventLog[LORA_EVENT_LOG];
static uint32_t eventCount = 0;
static portMUX_TYPE eventMux = portMUX_INITIALIZER_UNLOCKED;

void getLoraEventsJson(JsonArray out)
{
    LoraEvent copy[LORA_EVENT_LOG];
    uint32_t count;
    taskENTER_CRITICAL(&eventMux);
    memcpy(copy, eventLog, sizeof(copy));
    count = eventCount;
    taskEXIT_CRITICAL(&eventMux);
    uint32_t n = count < LORA_EVENT_LOG ? count : LORA_EVENT_LOG;
    for (uint32_t i = 0; i < n; i++) // newest first
    {
        const LoraEvent &e = copy[(count - 1 - i) % LORA_EVENT_LOG];
        JsonObject o = out.createNestedObject();
        o["uptimeMs"] = e.ms;
        addTime(o, "time", e.time);
        o["event"] = (char *)e.name; // non-const: ArduinoJson copies it (the source is a stack copy)
        o["state"] = e.state;
    }
}

// ---------------------------------------------------------------------------
// Status
// ---------------------------------------------------------------------------
LoraStats getLoraStats(void)
{
    taskENTER_CRITICAL(&statsMux);
    LoraStats copy = stats;
    taskEXIT_CRITICAL(&statsMux);
    return copy;
}

int16_t getSnrTenfold(void) { return (int16_t)(getLoraStats().lastSnr * 10.0f); }
int16_t getRssi(void) { return (int16_t)getLoraStats().lastRssi; }

static void updateStats(int16_t state)
{
    // Called from the LoRaWAN task only (owns node).
    LoraStats s = getLoraStats();
    s.joined = joined;
    s.lastState = state;
    if (joined)
    {
        s.devAddr = node->getDevAddr();
        s.fCntUp = node->getFCntUp();
        s.fCntDown = node->getAFCntDown() > node->getNFCntDown() ? node->getAFCntDown() : node->getNFCntDown();
    }
    s.dutyCycle = node->dutyCycleMsPerHour();
    s.lastAirtimeMs = node->getLastToA();
    s.dutyWaitMs = node->timeUntilUplink();
    s.dutyWaitAtMs = millis();
    taskENTER_CRITICAL(&statsMux);
    stats = s;
    taskEXIT_CRITICAL(&statsMux);
}

static void updateRetryStats()
{
    // Called from the LoRaWAN task only (owns uplinkRetry).
    uint8_t pending = uplinkRetry.pending();
    UplinkRetryStats r = uplinkRetry.stats();
    taskENTER_CRITICAL(&statsMux);
    stats.retryPending = pending;
    stats.retry = r;
    taskEXIT_CRITICAL(&statsMux);
}

// Event log only (no MQTT): usable before the broker runs.
static void recordLoraEvent(const char *event, int16_t state, uint32_t ms, time_t t)
{
    taskENTER_CRITICAL(&eventMux);
    LoraEvent &e = eventLog[eventCount % LORA_EVENT_LOG];
    e.ms = ms;
    e.time = t;
    strlcpy(e.name, event, sizeof(e.name));
    e.state = state;
    eventCount++;
    taskEXIT_CRITICAL(&eventMux);
}

static void publishLoraEvent(const char *event, int16_t state)
{
    uint32_t ms = millis();
    time_t t = deviceTimeOrZero();
    recordLoraEvent(event, state, ms, t);

    DynamicJsonDocument doc(256);
    doc["uptimeMs"] = ms;
    addTime(doc.as<JsonObject>(), "time", t);
    doc["event"] = event;
    doc["state"] = state;
    String message;
    serializeJson(doc, message);
    Serial.printf("[LoRaWAN] %s\n", message.c_str());
    mqttPublish("lora/event", message);
}

// ---------------------------------------------------------------------------
// Persistence: DevNonce/JoinNonce counters and the session (frame counters, keys)
// survive reboots, so the node neither reuses DevNonces (rejected by LoRaWAN 1.0.4/1.1
// servers) nor rejoins on every boot. RadioLib 8 calls these whenever a buffer changes
// (join, uplink, MAC commands).
// ---------------------------------------------------------------------------
static const char *KEY_PERSIST = "persist8";
static const char *KEY_SESSION = "session8";

static void storeBuffer(const char *key, uint8_t *buf, size_t len)
{
    if (store.putBytes(key, buf, len) != len)
        Serial.printf("[LoRaWAN] saving %s failed\n", key);
}

static void restoreBuffer(const char *key, uint8_t *buf, size_t len)
{
    // A missing or wrong-size entry stays all zeros: RadioLib rejects its signature.
    memset(buf, 0, len);
    if (store.isKey(key) && store.getBytesLength(key) == len)
        store.getBytes(key, buf, len);
}

static void storePersistCb(uint8_t *buf, size_t len) { storeBuffer(KEY_PERSIST, buf, len); }
static void restorePersistCb(uint8_t *buf, size_t len) { restoreBuffer(KEY_PERSIST, buf, len); }
static void storeSessionCb(uint8_t *buf, size_t len) { storeBuffer(KEY_SESSION, buf, len); }
static void restoreSessionCb(uint8_t *buf, size_t len) { restoreBuffer(KEY_SESSION, buf, len); }

void clearLoraPersistence(bool keepNonces)
{
    Preferences p;
    if (p.begin(PERSIST_NS, false))
    {
        if (keepNonces)
            p.remove(KEY_SESSION);
        else
            p.clear();
        p.end();
    }
}

// ---------------------------------------------------------------------------
// Keys: nothing is transmitted without them (lora-keys.h)
// ---------------------------------------------------------------------------
static bool waitingForKeys = false;

LoraKeys loraConfiguredKeys()
{
#ifdef OTAA_ACTIVATION
    xSemaphoreTake(configLock, portMAX_DELAY);
    LoraKeys k = loraOtaaKeys(nodeConfig.devEui, nodeConfig.appKey, nodeConfig.hasNwkKey, nodeConfig.nwkKey);
    xSemaphoreGive(configLock);
    return k;
#else
    return loraAbpKeys(devAddr, nwkSKey, appSKey);
#endif
}

bool loraWaitingForKeys() { return waitingForKeys; }

const char *loraNotRunningText()
{
    if (!waitingForKeys)
        return "LoRaWAN is not running";
#ifdef OTAA_ACTIVATION
    return loraConfiguredKeys() == LoraKeys::Ready
               ? "LoRaWAN keys are saved, reboot to start the join"
               : "LoRaWAN is waiting for keys: enter DevEUI and AppKey under Settings > LoRaWAN, then reboot";
#else
    return "LoRaWAN is waiting for keys: this ABP build has none (keyfiles/lorawan-keys.h)";
#endif
}

void loraRequestRejoin()
{
    rejoinRequested = true;
}

bool loraQueueUplink(uint8_t fPort, const uint8_t *data, size_t length)
{
    if (length > UPLINK_RETRY_MAX_BYTES)
        return false;
    linkMessage *msg = (linkMessage *)pvPortMalloc(sizeof(linkMessage));
    if (msg == NULL)
        return false;
    msg->fport = fPort;
    msg->length = length;
    msg->data = (uint8_t *)pvPortMalloc(length ? length : 1);
    if (msg->data == NULL)
    {
        vPortFree(msg);
        return false;
    }
    memcpy(msg->data, data, length);
    if (xQueueSendToFront(uplinkQueue, &msg, 0) != pdTRUE) // manual uplinks go first
    {
        vPortFree(msg->data);
        vPortFree(msg);
        return false;
    }
    return true;
}

// Sleep up to `ms`, waking early when a rejoin was requested.
static void interruptibleDelay(uint32_t ms)
{
    while (ms > 0 && !rejoinRequested)
    {
        uint32_t step = ms > 500 ? 500 : ms;
        vTaskDelay(pdMS_TO_TICKS(step));
        ms -= step;
    }
}

static void restorePersistence()
{
    if (!store.isKey(KEY_PERSIST))
    {
        Serial.println(F("[LoRaWAN] no saved nonces, starting fresh"));
        return;
    }
    int16_t state = node->loadBuffers();
    // NONE: nonces and session restored. SESSION_DISCARDED (or a session signature error):
    // nonces restored, join needed. NONCES_DISCARDED: other keys, start fresh.
    sessionRestorePending = (state == RADIOLIB_ERR_NONE) && store.isKey(KEY_SESSION);
    Serial.printf("[LoRaWAN] restore nonces/session: %d%s\n", state, sessionRestorePending ? " (session restored)" : "");
}

// ---------------------------------------------------------------------------
// Activation
// ---------------------------------------------------------------------------
static int16_t setupNode()
{
    int16_t state;
#ifdef OTAA_ACTIVATION
    state = node->beginOTAA(nodeConfig.joinEui, nodeConfig.devEui,
                            nodeConfig.hasNwkKey ? nodeConfig.nwkKey : NULL, // NULL = LoRaWAN 1.0.x
                            nodeConfig.appKey);
#else
    // LoRaWAN 1.0.x ABP: only NwkSKey (as NwkSEncKey) and AppSKey.
    state = node->beginABP(devAddr, NULL, NULL, nwkSKey, appSKey);
#endif
    node->scanGuardA = LORAWAN_SCAN_GUARD_A;
    // Enforce the region's duty cycle (EU868: 1 %; no effect in regions without one): RadioLib
    // then refuses an uplink or join request until the airtime of the last one fits the budget.
    node->setDutyCycle(true);
    node->setCallbackStorePersistence(storePersistCb);
    node->setCallbackRestorePersistence(restorePersistCb);
    node->setCallbackStoreSession(storeSessionCb);
    node->setCallbackRestoreSession(restoreSessionCb);
    return state;
}

static uint8_t lastJoinDr = 0;

// The band the node runs on: LORAWAN_REGION, or for a single-channel network a copy that
// keeps only the first default channel, at LORAWAN_SINGLE_CHANNEL_DR.
static LoRaWANBand_t singleChannelBand;
static const LoRaWANBand_t *activeBand = &LORAWAN_REGION;
static bool singleChannelActive = false;

static const LoRaWANBand_t *selectBand()
{
    singleChannelActive = false;
    if (!nodeConfig.singleChannel)
        return &LORAWAN_REGION;
    if (LORAWAN_REGION.bandType != RADIOLIB_LORAWAN_BAND_DYNAMIC)
    {
        Serial.println(F("[LoRaWAN] single-channel mode needs a region with dynamic channels: ignored"));
        return &LORAWAN_REGION;
    }
    singleChannelBand = LORAWAN_REGION;
    LoRaWANChannel_t &ch = singleChannelBand.txFreqs[0];
    ch.drMin = ch.drMax = ch.dr = LORAWAN_SINGLE_CHANNEL_DR;
    const LoRaWANChannel_t none = RADIOLIB_LORAWAN_CHANNEL_NONE; // RadioLib skips freq 0
    singleChannelBand.txFreqs[1] = none;
    singleChannelBand.txFreqs[2] = none;
    singleChannelActive = true;
    Serial.printf("[LoRaWAN] single-channel network: %lu00 Hz, DR%u\n", (unsigned long)ch.freq, LORAWAN_SINGLE_CHANNEL_DR);
    return &singleChannelBand;
}

// ADR has nothing to adjust on a single-channel network (one channel, one data rate) and
// only adds downlinks (LinkADRReq), so it stays off there whatever lora.adr says.
static bool adrWanted()
{
    return nodeConfig.adr && !singleChannelActive;
}

size_t loraMaxPayloadBytes()
{
    if (!nodeConfig.singleChannel)
        return PAYLOAD_MAX_BYTES;
    return min((size_t)LORAWAN_REGION.payloadLenMax[LORAWAN_SINGLE_CHANNEL_DR], (size_t)PAYLOAD_MAX_BYTES);
}

static uint32_t joinAirtimeMs(uint8_t dr)
{
    const auto &d = activeBand->dataRates[dr];
    return radio->calculateTimeOnAir(d.modem, d.dr, d.pc, 23) / 1000UL;
}

// One activation attempt (setupNode() must have run once before). Returns true when a
// session is active.
static bool activate(uint32_t attempt)
{
    static const uint8_t joinDrs[] = LORAWAN_JOIN_DRS;
    const uint8_t nDrs = sizeof(joinDrs) / sizeof(joinDrs[0]);
    uint8_t dr = singleChannelActive ? LORAWAN_SINGLE_CHANNEL_DR : joinDrs[attempt < nDrs ? attempt : nDrs - 1];

    lastJoinDr = dr;
    // A pending restored session keeps its own data rate.
    bool restoring = sessionRestorePending;
    if (!restoring)
        node->setDatarate(dr);
    sessionRestorePending = false;
    int16_t state;
    printEvent(millis(), activationMode == ActivationMode::OTAA ? "Joining..." : "Activating...");
    if (restoring)
        Serial.println(F("[LoRaWAN] activating saved session"));
    else
        Serial.printf("[LoRaWAN] activation attempt %lu at DR%u\n", (unsigned long)attempt + 1, dr);

#ifdef OTAA_ACTIVATION
    state = node->activateOTAA(); // RadioLib saves the consumed DevNonce via the callbacks
#else
    state = node->activateABP();
#endif

    taskENTER_CRITICAL(&statsMux);
    stats.joinAttempts++;
    stats.dataRate = dr;
    taskEXIT_CRITICAL(&statsMux);

    if (state == RADIOLIB_LORAWAN_NEW_SESSION || state == RADIOLIB_LORAWAN_SESSION_RESTORED)
    {
        joined = true;
        if (state == RADIOLIB_LORAWAN_NEW_SESSION)
            node->saveSessionAfterJoin(); // RadioLib 8.0.0 saved it as not yet active
        node->setADR(adrWanted());
        updateStats(state);
        bool restored = (state == RADIOLIB_LORAWAN_SESSION_RESTORED);
        printEvent(millis(), restored ? "Session restored" : "Joined");
        publishLoraEvent(restored ? "session_restored" : "joined", state);
        Serial.printf("[LoRaWAN] DevAddr %08lX\n", (unsigned long)node->getDevAddr());
        printFrameCounters();
        return true;
    }

    joined = false;
    updateStats(state);
    printEvent(millis(), "Join failed");
    publishLoraEvent("join_failed", state);
    return false;
}

// ---------------------------------------------------------------------------
// Uplink / downlink
// ---------------------------------------------------------------------------
// Returns the RadioLib state: >= 0 sent (> 0: downlink in that Rx window), < 0 failed.
static int16_t sendUplink(const linkMessage *msg)
{
    // Not on a session that is about to be dropped, and not while the duty cycle forbids it
    // (RadioLib tracks the airtime; the task takes no uplink then, so this is only a safety
    // net): a temporary error, so the uplink is retried later.
    RadioLibTime_t wait = node->timeUntilUplink();
    if (wait > 0 || rejoinRequested)
    {
        if (wait > 0)
            Serial.printf("[LoRaWAN] duty cycle: uplink deferred, next one allowed in %lu s\n", (unsigned long)(wait / 1000 + 1));
        else
            Serial.println(F("[LoRaWAN] rejoin requested: uplink deferred"));
        return RADIOLIB_ERR_UPLINK_UNAVAILABLE;
    }

    uint8_t down[256];
    size_t downLen = 0;
    LoRaWANEvent_t evUp, evDown;
    evDown.fPort = 0;

    // Link check (and network time while the clock is not set) piggybacks on this uplink.
    LoraStats before = getLoraStats();
    bool linkCheck = nodeConfig.linkCheckEvery && before.uplinksSinceCheck + 1 >= nodeConfig.linkCheckEvery;
    bool timeReq = linkCheck && !deviceTimeValid();
    if (linkCheck)
        node->sendMacCommandReq(RADIOLIB_LORAWAN_MAC_LINK_CHECK);
    if (timeReq)
        node->sendMacCommandReq(RADIOLIB_LORAWAN_MAC_DEVICE_TIME);

    Serial.printf("[LoRaWAN] uplink fPort %u, %u bytes%s\n", msg->fport, msg->length, linkCheck ? " + LinkCheckReq" : "");
    setTxIndicatorsOn(true);
    int16_t state = node->sendReceive(msg->data, msg->length, msg->fport, down, &downLen, false, &evUp, &evDown);
    setTxIndicatorsOn(false);

    if (state < RADIOLIB_ERR_NONE)
    {
        Serial.printf("[LoRaWAN] uplink failed: %d\n", state);
        if (state == RADIOLIB_ERR_PACKET_TOO_LONG || state == RADIOLIB_ERR_INVALID_PAYLOAD)
            Serial.printf("[LoRaWAN] payload of %u bytes does not fit DR%u; dropped\n", msg->length, getLoraStats().dataRate);
        if (state == RADIOLIB_ERR_NETWORK_NOT_JOINED)
            joined = false;
        updateStats(state);
        publishLoraEvent("uplink_failed", state);
        return state;
    }

    uint32_t ms = millis(); // frame counters were saved by RadioLib (session callback)
    time_t t = deviceTimeOrZero();
    taskENTER_CRITICAL(&statsMux);
    stats.lastUplinkMs = ms;
    stats.lastUplinkTime = t;
    stats.dataRate = evUp.datarate;
    taskEXIT_CRITICAL(&statsMux);

    reportUplink(msg);

    if (linkCheck)
    {
        uint8_t margin = 0, gateways = 0;
        bool answered = state > 0 && node->getMacLinkCheckAns(&margin, &gateways) == RADIOLIB_ERR_NONE;
        LoraStats s = getLoraStats();
        s.uplinksSinceCheck = 0;
        if (answered)
        {
            s.linkFailures = 0;
            s.linkMargin = margin;
            s.linkGateways = gateways;
            s.linkCheckMs = millis();
            s.linkCheckTime = deviceTimeOrZero();
            Serial.printf("[LoRaWAN] link check: margin %u dB, %u gateway(s)\n", margin, gateways);
        }
        else
            s.linkFailures++;
        taskENTER_CRITICAL(&statsMux);
        stats = s;
        taskEXIT_CRITICAL(&statsMux);
        if (answered)
            publishLoraEvent("link_check_ok", margin);
        else
        {
            publishLoraEvent("link_check_failed", s.linkFailures);
            if (s.linkFailures >= nodeConfig.linkCheckMaxFail)
            {
                Serial.printf("[LoRaWAN] %u link checks unanswered: rejoining\n", s.linkFailures);
                publishLoraEvent("link_lost", s.linkFailures);
                rejoinRequested = true;
            }
        }
    }
    else
    {
        taskENTER_CRITICAL(&statsMux);
        stats.uplinksSinceCheck++;
        taskEXIT_CRITICAL(&statsMux);
    }

    if (timeReq && state > 0)
    {
        uint32_t unix = 0;
        uint16_t ms = 0;
        if (node->getMacDeviceTimeAns(&unix, &ms, true) == RADIOLIB_ERR_NONE && unix > 1609459200UL)
        {
            setTime(unix);
            Serial.printf("[LoRaWAN] clock set from network (DeviceTimeAns): %lu UTC\n", (unsigned long)unix);
            publishLoraEvent("time_from_network", 0);
        }
    }

    if (state > 0) // downlink received in Rx window `state`
    {
        float rssi = radio->getRSSI();
        float snr = radio->getSNR();
        taskENTER_CRITICAL(&statsMux);
        stats.lastRssi = rssi;
        stats.lastSnr = snr;
        stats.lastDownlinkMs = millis();
        stats.lastDownlinkTime = deviceTimeOrZero();
        taskEXIT_CRITICAL(&statsMux);
        Serial.printf("[LoRaWAN] downlink in Rx%d: fPort %u, %u bytes, RSSI %.1f dBm, SNR %.1f dB\n",
                      state, evDown.fPort, (unsigned)downLen, rssi, snr);
        printDownlinkInfo(evDown.fPort, down, downLen);
        if (evDown.fPort > 0 && downLen > 0) // fPort 0 = MAC commands only, handled by RadioLib
            processDownlink(millis(), evDown.fPort, down, (uint8_t)downLen);
    }
    updateStats(state);
    printFrameCounters();
    return state;
}

// After an attempt: keep a temporarily failed uplink for a retry, count a successful retry.
static void trackUplink(const UplinkRetryEntry &e, int16_t state)
{
    if (state >= RADIOLIB_ERR_NONE)
        uplinkRetry.sent(e);
    else if (uplinkRetry.failed(e, state, millis(), (uint32_t)node->timeUntilUplink()))
    {
        uint32_t in = uplinkRetry.nextDueInMs(millis());
        Serial.printf("[LoRaWAN] fPort %u: retry %u/%u in %lu s\n", e.fPort, e.failures + 1,
                      uplinkRetry.config().maxRetries, (unsigned long)(in / 1000));
        publishLoraEvent("uplink_retry", e.failures + 1);
    }
    else if (uplinkErrorIsTemporary(state))
    {
        Serial.printf("[LoRaWAN] fPort %u: no retry left, dropped\n", e.fPort);
        publishLoraEvent("uplink_dropped", state);
    }
    updateRetryStats();
}

void processDownlink(uint32_t timestamp, uint8_t fPort, uint8_t *data, uint8_t dataLength)
{
    // Copy the application downlink into downlinkQueue for handleDownlinkMsgTask.
    linkMessage *msg = (linkMessage *)pvPortMalloc(sizeof(linkMessage));
    if (msg == NULL)
    {
        Serial.println(F("Failed to allocate heap memory."));
        return;
    }
    msg->fport = fPort;
    msg->length = dataLength;
    msg->data = (uint8_t *)pvPortMalloc(dataLength);
    if (msg->data == NULL)
    {
        vPortFree(msg);
        Serial.println(F("Failed to allocate heap memory for downlink data."));
        return;
    }
    memcpy(msg->data, data, dataLength);
    if (xQueueSend(downlinkQueue, &msg, 0) != pdTRUE)
    {
        Serial.println(F("downlinkQueue full, dropping downlink."));
        vPortFree(msg->data);
        vPortFree(msg);
    }
}

// ---------------------------------------------------------------------------
// LoRaWAN task: sole owner of `radio` and `node`
// ---------------------------------------------------------------------------
// Where nextUplink() finds fresh uplinks: uplinkQueue (manual) and the payload definitions.
struct UplinkSources
{
    bool peekManual(uint8_t &fPort)
    {
        linkMessage *msg;
        if (xQueuePeek(uplinkQueue, &msg, 0) != pdTRUE)
            return false;
        fPort = msg->fport;
        return true;
    }
    bool takeManual(UplinkRetryEntry &out)
    {
        linkMessage *msg;
        return xQueueReceive(uplinkQueue, &msg, 0) == pdTRUE && consume(msg, out);
    }
    bool payloadPending(uint8_t fPort) { return payloadsPendingOnPort(fPort); }
    bool takePayload(UplinkRetryEntry &out) { return consume(payloadsTakeUplink(), out); }

private:
    // Copy the message into `out` and free it.
    static bool consume(linkMessage *msg, UplinkRetryEntry &out)
    {
        if (!msg)
            return false;
        out.fPort = msg->fport;
        out.length = msg->length; // <= UPLINK_RETRY_MAX_BYTES (loraQueueUplink, payloads)
        memcpy(out.data, msg->data, out.length);
        vPortFree(msg->data);
        vPortFree(msg);
        return true;
    }
};

void radioLibTask(void *parameter)
{
    // beginOTAA() resets the DevNonce counter, so it runs exactly once per boot,
    // followed by restoring the persisted nonces/session.
    int16_t state = setupNode();
    if (state != RADIOLIB_ERR_NONE)
    {
        Serial.printf("[LoRaWAN] begin failed: %d. LoRaWAN disabled.\n", state);
        publishLoraEvent("begin_failed", state);
        vTaskDelete(NULL);
    }
    restorePersistence();

    uint32_t attempt = 0;
    bool adrApplied = adrWanted();
    while (true)
    {
        if (rejoinRequested)
        {
            rejoinRequested = false;
            Serial.println(F("[LoRaWAN] rejoin requested"));
            publishLoraEvent("rejoin_requested", 0);
            node->clearSession(); // keeps the DevNonce counter
            if (store.isKey(KEY_SESSION))
                store.remove(KEY_SESSION);
            joined = false;
            taskENTER_CRITICAL(&statsMux);
            stats.linkFailures = 0;
            stats.uplinksSinceCheck = 0;
            taskEXIT_CRITICAL(&statsMux);
            sessionRestorePending = false;
            attempt = 0;
            updateStats(RADIOLIB_ERR_NONE);
        }

        if (joined && adrApplied != adrWanted())
        {
            adrApplied = adrWanted();
            node->setADR(adrApplied);
        }

        if (!joined)
        {
            if (node->isActivated())
                node->clearSession(); // server forgot us: rejoin, keep the nonce counters
            interruptibleDelay(node->timeUntilUplink()); // duty cycle: a join request counts too
            if (!activate(attempt++))
            {
                // 1% duty cycle: wait at least 100x the airtime of the join request just sent
                // (23 bytes PHY payload at that attempt's data rate; the radio itself is left
                // in the Rx2 configuration, so it can't be asked).
                uint32_t toaMs = joinAirtimeMs(lastJoinDr);
                uint32_t waitMs = max((uint32_t)LORAWAN_JOIN_RETRY_MIN_SECONDS * 1000UL, toaMs * 100UL);
                waitMs = max(waitMs, (uint32_t)node->timeUntilUplink()); // RadioLib 8: UPLINK_UNAVAILABLE until then
                Serial.printf("[LoRaWAN] retrying join in %lu s\n", (unsigned long)(waitMs / 1000));
                interruptibleDelay(waitMs);
                continue;
            }
            attempt = 0;
        }

        // The next uplink: manual uplinks (web UI/API) first, then a due retry, then the
        // payload that has waited longest; nothing while the duty cycle forbids an uplink
        // (nextUplink() in uplink-retry.h).
        static UplinkRetryEntry entry; // static: ~230 bytes, the task's stack stays small
        static bool dutyWaitLogged = false;
        UplinkSources sources;
        uint32_t dutyWait = (uint32_t)node->timeUntilUplink();
        UplinkSource source = nextUplink(uplinkRetry, sources, millis(), dutyWait, entry);
        updateRetryStats(); // takeDue() may have dropped expired retries, or one was discarded
        if (source == UPLINK_NONE)
        {
            bool queued = uxQueueMessagesWaiting(uplinkQueue) > 0;
            if (dutyWait > 0 && !dutyWaitLogged && (queued || uplinkRetry.pending()))
            {
                dutyWaitLogged = true;
                Serial.printf("[LoRaWAN] duty cycle: next uplink in %lu s\n", (unsigned long)(dutyWait / 1000 + 1));
            }
            // Look again in 1 s or when the duty cycle allows. A new manual uplink ends the
            // wait early, unless one is queued already (it waits for the duty cycle or for the
            // retry on its fPort).
            uint32_t waitMs = dutyWait > 0 && dutyWait < 1000 ? dutyWait : 1000;
            linkMessage *first;
            if (queued)
                interruptibleDelay(waitMs);
            else
                xQueuePeek(uplinkQueue, &first, pdMS_TO_TICKS(waitMs));
            continue;
        }
        dutyWaitLogged = false;
        if (source == UPLINK_RETRY)
            Serial.printf("[LoRaWAN] retrying fPort %u (retry %u)\n", entry.fPort, entry.failures);

        linkMessage view = {entry.fPort, entry.data, entry.length};
        RadioLibTime_t lastEnd = node->uplinkEndMs();
        state = sendUplink(&view);
        trackUplink(entry, state);
        // Only now the payload counts as sent (its lastUplink, minInterval); a failed attempt
        // that is kept for a retry gets here again when the retry went out.
        if (entry.source == UPLINK_PAYLOAD && uplinkWentOut(state, node->uplinkEndMs() != lastEnd))
            payloadsUplinkSent(entry.fPort);

        // At most one uplink per configured interval (TTN fair use); the duty cycle may ask
        // for more (waited for above). Nothing went out when the uplink was deferred (rejoin).
        if (state != RADIOLIB_ERR_UPLINK_UNAVAILABLE)
            interruptibleDelay(nodeConfig.uplinkIntervalS * 1000UL);
    }
}

void initRadioLib()
{
    // boardInit(InitType::Hardware) must be called before any other hardware access.
    bool hardwareInitSucceeded = boardInit(InitType::Hardware);

#ifdef USE_DISPLAY
    initDisplay();
#endif
#ifdef USE_SERIAL
    initSerial(MONITOR_SPEED, WAITFOR_SERIAL_SECONDS);
#endif
    boardInit(InitType::PostInitSerial);
#if defined(USE_SERIAL) || defined(USE_DISPLAY)
    printHeader();
#endif

    if (hardwareInitSucceeded && radio == nullptr)
    {
        Serial.println(F("No radio on this board: LoRaWAN disabled."));
        return;
    }
    int16_t state = hardwareInitSucceeded ? boardRadioBegin() : RADIOLIB_ERR_UNKNOWN;
    if (!hardwareInitSucceeded || state != RADIOLIB_ERR_NONE)
    {
        Serial.printf("Error: radio init failed (%d). LoRaWAN disabled.\n", state);
#ifdef USE_DISPLAY
        display.setCursor(COL_0, STATUS_ROW);
        display.print(F("Radio failed"));
#endif
        return; // keep WiFi/MQTT/web running without LoRaWAN
    }
    Serial.println(F("Radio initialised"));

    // No keys: no join request, no uplink, no LoRaWAN task (the only code that transmits).
    // Decided once per boot, like the keys themselves (beginOTAA() runs once per boot).
    LoraKeys keys = loraConfiguredKeys();
    if (!loraMayTransmit(keys))
    {
        waitingForKeys = true;
        int16_t sleepState = radio->sleep();
        Serial.printf("[LoRaWAN] waiting for keys (%s not set): nothing is transmitted, radio %s.\n", loraKeysMissing(keys),
                      sleepState == RADIOLIB_ERR_NONE ? "asleep" : "idle");
#ifdef OTAA_ACTIVATION
        Serial.println(F("[LoRaWAN] enter DevEUI and AppKey in the web UI (Settings > LoRaWAN) and reboot; the join starts then."));
#else
        Serial.println(F("[LoRaWAN] ABP keys are compiled in: fill in keyfiles/lorawan-keys.h and flash again."));
#endif
        printEvent(millis(), "No LoRaWAN keys");
        recordLoraEvent("waiting_for_keys", 0, millis(), deviceTimeOrZero());
        return; // WiFi/MQTT/web keep running
    }

    activeBand = selectBand();
    node = new Node(radio, activeBand, LORAWAN_SUBBAND);

    store.begin(PERSIST_NS, false);

    xTaskCreatePinnedToCore(
        radioLibTask,     /* Task function. */
        "RadioLib Task",  /* String with name of task. */
        12000,            /* Stack size in words. */
        NULL,             /* Parameter passed as input of the task */
        2,                /* Priority of the task. */
        &RadioLibTask,    /* Task handle. */
        1                 /* Pinned CPU core. */
    );
}
