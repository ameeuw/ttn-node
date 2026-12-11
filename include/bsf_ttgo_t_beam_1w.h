/*******************************************************************************
 *
 *  File:         bsf_ttgo_t_beam_1w.h
 *
 *  Description:  Board Support File for LilyGO T-Beam 1W
 *                (ESP32-S3 + SX1262 + 1 W PA + LNA, SH1106 OLED, L76K GPS, fan).
 *
 *                !! Never transmit without an antenna attached: it can destroy the PA. !!
 *
 *                Sources: LilyGO utilities.h (T_BEAM_1W), Meshtastic variant
 *                variants/esp32s3/t-beam-1w/variant.h, and measurements on this board
 *                (see t-beam-1w-lorawan project, 2026-12-09).
 *
 *                RF front end:
 *                  - RADIO_LDO_EN (GPIO40) powers SX1262 + PA + LNA. MUST be HIGH before radio.begin().
 *                  - DIO2 drives the PA path (RadioLib enables DIO2-as-RF-switch by default).
 *                  - RADIO_CTRL (GPIO21) enables the LNA: HIGH in RX, LOW in TX/idle
 *                    (driven by RadioLib's RF switch table).
 *                  - External PA gain ~10 dB (Meshtastic TX_GAIN_LORA): the SX1262 is driven
 *                    TX_PA_GAIN_DB below the LoRaWAN EIRP target (16 dBm in EU868) so the
 *                    antenna port stays near the legal limit. With TX_PA_GAIN_DB=0 the board
 *                    radiates ~26 dBm, about 10x the EU868 limit.
 *                  - PA needs >= 800 us ramp time (RadioLib default is 200 us).
 *                  - TCXO on DIO3: 1.6 V tested on this board (Meshtastic uses 1.8 V).
 *
 *                CONNECTIONS AND PIN DEFINITIONS:
 *
 *                SPI/LoRa            GPIO          I2C (SH1106)   GPIO
 *                ---                 ----          ---            ----
 *                MOSI  <――――――――――>  11            SDA   <――――>   8
 *                MISO  <――――――――――>  12            SCL   <――――>   9
 *                SCK   <――――――――――>  13
 *                NSS   <――――――――――>  15            GPS (L76K)     GPIO
 *                RST   <――――――――――>   3            ---            ----
 *                BUSY  <――――――――――>  38            RX    <――――>   5
 *                DIO1  <――――――――――>   1            TX    <――――>   6
 *                LDO_EN<――――――――――>  40            PPS   <――――>   7
 *                CTRL  <――――――――――>  21 (LNA)      EN    <――――>  16
 *                SD CS <――――――――――>  10 (shares SPI with the radio)
 *                LED   <――――――――――>  18            FAN   <――――>  41
 *                BTN1  <――――――――――>   0            BTN2  <――――>  17
 *
 *  Identifiers:  PlatformIO board: esp32-s3-devkitc-1 (16 MB flash, OPI PSRAM)
 *
 ******************************************************************************/

#pragma once

#ifndef BSF_TTGO_T_BEAM_1W_H_
#define BSF_TTGO_T_BEAM_1W_H_

enum class InitType
{
    Hardware,
    PostInitSerial
};
enum class PrintTarget
{
    All,
    Serial,
    Display
};

#include <RadioLib.h>
#include "SPI.h"
#include "Wire.h"
#include "Arduino.h"

#ifdef USE_DISPLAY
#include "U8x8lib.h"
#endif

#define DEVICEID_DEFAULT "ttgo-tbeam-1w" // Default deviceid value

#define TBEAM1W_SPI_MOSI 11
#define TBEAM1W_SPI_MISO 12
#define TBEAM1W_SPI_SCK 13
#define TBEAM1W_SD_CS 10
#define TBEAM1W_RADIO_CS 15
#define TBEAM1W_RADIO_RST 3
#define TBEAM1W_RADIO_BUSY 38
#define TBEAM1W_RADIO_DIO1 1
#define TBEAM1W_RADIO_LDO_EN 40
#define TBEAM1W_RADIO_CTRL 21
#define TBEAM1W_I2C_SDA 8
#define TBEAM1W_I2C_SCL 9
#define TBEAM1W_GPS_EN 16
#define TBEAM1W_FAN 41

// Power: no PMU and no charger. The 2S battery (7.4 V, NP-F970/NP-F550) is measured on
// GPIO4 through a 300k/150k divider; a 10k NTC (B 3950, 10k series resistor to 3.3 V)
// on GPIO14 measures the board temperature (LilyGO utilities.h, T_BEAM_1W).
#define BATTERY_ADC_PIN 4
#define BATTERY_ADC_DIVIDER 3.0f // (300k + 150k) / 150k
#define BATTERY_CELLS 2
// 2S Li-ion open-circuit voltage for 100 %, 90 %, ... 0 % (Meshtastic t-beam-1w OCV_ARRAY)
#define BATTERY_OCV_MV {7950, 7850, 7750, 7580, 7440, 7310, 7150, 7005, 6860, 6685, 6000}
#define NTC_ADC_PIN 14

// GPS UART pins (ESP32 side), used by gps.cpp
#define GPS_RX 5
#define GPS_TX 6

// TCXO reference voltage on DIO3 (V).
#ifndef TBEAM1W_TCXO_VOLTAGE
#define TBEAM1W_TCXO_VOLTAGE Voltage1V6 // RadioLibTCXOVoltage_t
#endif

// External PA gain in dB (Meshtastic TX_GAIN_LORA for the SX1262 module). Not measured
// here; tested 2026-12-09: with 10 the gateway (~140 dB path loss) heard nothing, with 0
// (illegal power) joins worked at SF12 with -132 dBm at the gateway. Legal power needs a
// closer gateway or a better antenna, not a lower value here.
#ifndef TX_PA_GAIN_DB
#define TX_PA_GAIN_DB 10
#endif

#endif // BSF_TTGO_T_BEAM_1W_H_
