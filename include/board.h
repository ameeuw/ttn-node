#pragma once

// ---------------------------------------------------------------------------
// Board interface
// ---------------------------------------------------------------------------
// Each board lives in its own folder, src/boards/<name>/:
//   board-config.h  what the board has: device id, pins and capabilities. Macros only,
//                   no includes, so any file can include it.
//   board.cpp       the radio object, the display and the two functions below.
// The env in platformio.ini picks the folder:
//   build_src_filter = ${env.build_src_filter} +<boards/<name>/>
//   build_flags      = ${env.build_flags} -I src/boards/<name>
//
// board-config.h:
//   DEVICEID_DEFAULT       required: default device id and WiFi hostname
//   NO_RADIO               the board has no LoRa radio (web/MQTT development)
//   HAS_GPS                GPS on GPS_RX / GPS_TX (ESP32-side UART pins)
//   HAS_AXP_PMU            AXP192/AXP2101 on AXP_SDA / AXP_SCL, interrupt on AXP_IRQ
//   BATTERY_ADC_PIN ...    battery voltage on an ADC pin instead of a PMU (see power.h)
//   USE_EPAPER             the display is an e-paper panel (epaper-console.h), not U8x8
//   BOARD_LED_PIN, BOARD_LED_ACTIVE_LEVEL  onboard LED for USE_LED (EasyLed::ActiveLevel::High/Low)
// Build options (USE_DISPLAY, USE_LED, USE_RTC, USE_SD) stay in platformio.ini.

#include <Arduino.h>
#include <RadioLib.h>
#include <SPI.h>
#include <Wire.h>
#include "board-config.h"
#if defined(USE_DISPLAY) && !defined(USE_EPAPER)
#include <U8x8lib.h>
#endif

#ifndef DEVICEID_DEFAULT
#error "board-config.h must define DEVICEID_DEFAULT"
#endif

enum class InitType
{
    Hardware,       // first thing in setup: power rails, buses; sets `radio`
    PostInitSerial  // after Serial and display are up: board-specific diagnostics
};

enum class PrintTarget
{
    All,
    Serial,
    Display
};

// InitType::Hardware sets `radio` (radiolib-node.h); boards with NO_RADIO leave it nullptr.
// Returns false when the hardware could not be initialised (LoRaWAN stays off).
bool boardInit(InitType initType);

// radio.begin() plus board specific setup (TCXO, RF switch, external PA). Called once,
// after boardInit(InitType::Hardware). Start from boardLoRaConfig().
int16_t boardRadioBegin();

// ---------------------------------------------------------------------------
// Region (same for every board; override in platformio.ini)
// ---------------------------------------------------------------------------
// RadioLib band (EU868, US915, AU915, AS923, IN865, KR920, CN470 ...) and sub-band
// (US915/AU915/CN470 only, 0 = all channels).
#ifndef LORAWAN_REGION
#define LORAWAN_REGION EU868
#endif
#ifndef LORAWAN_SUBBAND
#define LORAWAN_SUBBAND 0
#endif
// Frequency the radio starts on; LoRaWANNode retunes it (and sets SF, sync word and power)
// before every transmission.
#ifndef RADIO_INIT_FREQUENCY_KHZ
#define RADIO_INIT_FREQUENCY_KHZ 868100
#endif

inline ConfigLoRa_t boardLoRaConfig()
{
    ConfigLoRa_t config;
    config.frequency = RADIOLIB_UNIT_KILO(RADIO_INIT_FREQUENCY_KHZ);
    return config;
}
