/*******************************************************************************
 *
 *  File:         radiolib-node.h
 *
 *  Function:     RadioLib LoRaWAN node: board interface, LoRaWAN task, status.
 *
 *  Threading:    The LoRaWAN task (radioLibTask) is the ONLY code that touches the
 *                radio and the LoRaWANNode. RadioLib is not thread-safe and its calls
 *                block for whole Rx windows. Other tasks talk to it through
 *                uplinkQueue / downlinkQueue and read the cached getLoraStats().
 *
 *  License:      MIT License. See accompanying LICENSE file.
 *
 ******************************************************************************/

#ifndef RADIOLIB_NODE_H_
#define RADIOLIB_NODE_H_

#include "include.h"
#include "uplink-retry.h"
#include "lora-keys.h"

// RadioLib 8.0.0 workarounds (remove when fixed upstream):
// - activateOTAA() saves the session before marking it active (fixed after 8.0.0 in
//   RadioLib #1960), so a reboot before the first uplink finds no usable session (-1101).
//   saveSessionAfterJoin() stores it again once it is active.
class Node : public LoRaWANNode
{
public:
    using LoRaWANNode::LoRaWANNode;
    void saveSessionAfterJoin() { saveSessionBuffer(); }
    // Airtime budget in ms per hour as enforced by setDutyCycle(): the region's limit or less
    // (DutyCycleReq from the network); 0 = no limit.
    uint32_t dutyCycleMsPerHour() { return dutyCycle; }
    // millis() at the end of the last transmission; it changes with every uplink that the
    // radio started, whatever sendReceive() returns afterwards.
    RadioLibTime_t uplinkEndMs() { return tUplinkEnd; }
};

// - The LoRaWAN stack waits for RxDone/RxTimeout on the module's IRQ pin only (DIO0), but
//   the SX127x signals RxTimeout on DIO1. An empty Rx1 window then stays open for the full
//   maximum airtime, which at SF10-12 overlaps Rx2 (-1105 NO_RX_WINDOW). Wake on DIO1 too
//   (needs DIO1 wired: the Module's gpio pin).
template <class Radio>
class SX127xDio1Irq : public Radio
{
public:
    using Radio::Radio;
    void setIrqAction(void (*func)(void), bool rising = true) override
    {
        Radio::setIrqAction(func, rising);
        this->setDio1Action(func, rising ? this->getMod()->hal->GpioInterruptRising : this->getMod()->hal->GpioInterruptFalling);
    }
    void clearIrqAction() override
    {
        Radio::clearIrqAction();
        this->clearDio1Action();
    }
};

extern PhysicalLayer *radio; // set by boardInit(InitType::Hardware), see board.h
extern Node *node;           // created by initRadioLib() for `radio` and LORAWAN_REGION

#ifdef USE_SERIAL
typedef std::remove_reference<decltype(Serial)>::type SerialPort_t; // HardwareSerial or USB CDC (ESP32-S3)
extern SerialPort_t &serial;
#endif

#ifdef USE_LED
#ifndef BOARD_LED_PIN
#error "USE_LED: this board has no supported LED (BOARD_LED_PIN in board-config.h)"
#endif
extern EasyLed led;
#endif

#ifdef USE_DISPLAY
// U8x8 OLEDs, or an U8x8-compatible text console on e-paper boards (USE_EPAPER)
#ifdef USE_EPAPER
#include "epaper-console.h"
typedef EPaperConsole Display_t;
#else
typedef U8X8 Display_t;
#endif
extern Display_t &display;
#endif

// ---------------------------------------------------------------------------
// LoRaWAN configuration (override in platformio.ini or the board header)
// ---------------------------------------------------------------------------
#ifndef DO_WORK_INTERVAL_SECONDS     // Default minimum spacing between uplinks (runtime: nodeConfig)
#define DO_WORK_INTERVAL_SECONDS 300
#endif

// Extra Class A Rx window padding (RadioLib scanGuardA, ms; half opens the window earlier,
// and the window gets at least 10 ms + padding wide). RadioLib 8 alone keeps an SF7-SF9
// window open for only ~6 symbols (~25 ms at SF9). Downlinks via the TTN community gateway
// used for testing arrive a stable ~28 ms after the nominal Rx1/Rx2 time (measured on the
// T-Beam 1W, 2026-12-09), which such a window misses.
#ifndef LORAWAN_SCAN_GUARD_A
#define LORAWAN_SCAN_GUARD_A 60
#endif

// Join data rates tried in order (EU868: DR5 = SF7 ... DR0 = SF12); the last one repeats.
#ifndef LORAWAN_JOIN_DRS
#define LORAWAN_JOIN_DRS {5, 3, 1, 0}
#endif

#ifndef LORAWAN_ADR
#define LORAWAN_ADR true
#endif

// Single-channel networks (setting lora.singleChannel, e.g. the Tasmota LoRaWAN bridge, which
// listens on 868.1 MHz at SF9 only): joins and uplinks use the region's first default
// channel at LORAWAN_SINGLE_CHANNEL_DR only. Needs a region with dynamic channels (EU868 ...).
#ifndef LORAWAN_SINGLE_CHANNEL
#define LORAWAN_SINGLE_CHANNEL false // default of the setting
#endif
#ifndef LORAWAN_SINGLE_CHANNEL_DR
#define LORAWAN_SINGLE_CHANNEL_DR 3 // EU868 DR3 = SF9 (Tasmota bridge default)
#endif
// Largest uplink payload for the configured network (single-channel: limited by its DR).
size_t loraMaxPayloadBytes();

// Minimum pause after a failed join; the 1% duty cycle (100 x airtime) is applied on top.
#ifndef LORAWAN_JOIN_RETRY_MIN_SECONDS
#define LORAWAN_JOIN_RETRY_MIN_SECONDS 30
#endif

// Retries of uplinks that failed for a temporary reason (radio busy, TX timeout; see
// uplink-retry.h). Every attempt still waits the uplink interval. 0 retries = off: a failed
// send is not repeated (waiting for the duty cycle is not a failure and drops nothing).
#ifndef LORAWAN_UPLINK_RETRIES
#define LORAWAN_UPLINK_RETRIES 3
#endif
#ifndef LORAWAN_UPLINK_RETRY_BACKOFF_SECONDS // first retry; doubled for each further one
#define LORAWAN_UPLINK_RETRY_BACKOFF_SECONDS 30
#endif
#ifndef LORAWAN_UPLINK_RETRY_MAX_BACKOFF_SECONDS
#define LORAWAN_UPLINK_RETRY_MAX_BACKOFF_SECONDS 600
#endif
#ifndef LORAWAN_UPLINK_RETRY_MAX_AGE_SECONDS // give up this long after the first failure
#define LORAWAN_UPLINK_RETRY_MAX_AGE_SECONDS 900
#endif
#ifndef LORAWAN_UPLINK_RETRY_SLOTS // failed uplinks kept at once (one per fPort), ~230 bytes each
#define LORAWAN_UPLINK_RETRY_SLOTS 4
#endif

#if !defined(ABP_ACTIVATION) && !defined(OTAA_ACTIVATION)
#define OTAA_ACTIVATION
#endif
#if defined(ABP_ACTIVATION) && defined(OTAA_ACTIVATION)
#error Only one of ABP_ACTIVATION and OTAA_ACTIVATION can be defined.
#endif

enum class ActivationMode
{
    OTAA,
    ABP
};
#ifdef OTAA_ACTIVATION
const ActivationMode activationMode = ActivationMode::OTAA;
#else
const ActivationMode activationMode = ActivationMode::ABP;
#endif

#if defined(ABP_ACTIVATION) && defined(ABP_DEVICEID)
const char deviceId[] = ABP_DEVICEID;
#elif defined(DEVICEID)
const char deviceId[] = DEVICEID;
#else
const char deviceId[] = DEVICEID_DEFAULT;
#endif

#ifndef WAITFOR_SERIAL_SECONDS_DEFAULT
#define WAITFOR_SERIAL_SECONDS_DEFAULT 10
#endif
#ifndef WAITFOR_SERIAL_SECONDS
#define WAITFOR_SERIAL_SECONDS WAITFOR_SERIAL_SECONDS_DEFAULT
#endif
#ifndef MONITOR_SPEED
#define MONITOR_SPEED 115200
#endif

#define TIMESTAMP_WIDTH 12 // Number of columns to display eventtime (zero-padded)
#define MESSAGE_INDENT TIMESTAMP_WIDTH + 3

// ---------------------------------------------------------------------------
// Status (snapshot written by the LoRaWAN task, safe to read from other tasks)
// ---------------------------------------------------------------------------
struct LoraStats
{
    bool joined;
    uint32_t devAddr;
    uint32_t fCntUp;
    uint32_t fCntDown;
    uint8_t dataRate;
    int16_t lastState;     // last RadioLib status code
    uint32_t joinAttempts;
    float lastRssi;            // of the last received downlink
    float lastSnr;
    uint32_t lastUplinkMs;     // millis() of the last uplink, 0 = none
    time_t lastUplinkTime;     // UTC, 0 = unknown
    uint32_t lastDownlinkMs;   // millis() of the last downlink, 0 = none
    time_t lastDownlinkTime;   // UTC, 0 = unknown
    // Link check (LinkCheckReq/Ans): last answer and unanswered checks in a row
    uint32_t linkCheckMs;      // millis() of the last answer, 0 = none yet
    time_t linkCheckTime;      // UTC of the last answer, 0 = unknown
    uint8_t linkMargin;        // dB above the demodulation floor at the best gateway
    uint8_t linkGateways;      // number of gateways that received the check
    uint8_t linkFailures;      // unanswered checks in a row
    uint16_t uplinksSinceCheck;
    // Duty cycle (RadioLib): after an uplink the node stays silent until its airtime fits the budget
    uint32_t dutyCycle;        // airtime budget, ms per hour; 0 = no limit in this region
    uint32_t lastAirtimeMs;    // of the last uplink or join request
    uint32_t dutyWaitMs;       // wait until the next uplink is allowed, measured at dutyWaitAtMs
    uint32_t dutyWaitAtMs;     // millis()
    // Uplink retries (uplink-retry.h)
    uint8_t retryPending;      // failed uplinks waiting for a retry
    UplinkRetryStats retry;
};

extern volatile bool joined;
LoraStats getLoraStats(void);

// LoRaWAN keys (lora-keys.h). Without keys the node transmits nothing: initRadioLib() puts the
// radio to sleep and does not start the LoRaWAN task. Keys saved later take effect after the
// reboot that a change of LoRaWAN credentials needs anyway.
LoraKeys loraConfiguredKeys(void); // from the settings as they are now (OTAA) / the key file (ABP)
bool loraWaitingForKeys(void);     // decided at boot: the radio is held back for missing keys
// For API errors: why LoRaWAN is not running.
const char *loraNotRunningText(void);
int16_t getSnrTenfold(void);
int16_t getRssi(void);

extern TaskHandle_t RadioLibTask;
void radioLibTask(void *);
void initRadioLib(void);
void processDownlink(uint32_t timestamp, uint8_t fPort, uint8_t *data, uint8_t dataLength);

// Requests from other tasks (web UI). They are executed by the LoRaWAN task.
void loraRequestRejoin(void);                                           // forget session, join again
bool loraQueueUplink(uint8_t fPort, const uint8_t *data, size_t length); // front of uplinkQueue
void clearLoraPersistence(bool keepNonces = false); // erase the saved session (+ DevNonce counter)
void getLoraEventsJson(JsonArray out);                                  // newest first: {uptimeMs, time, event, state}

#endif // RADIOLIB_NODE_H_
