/*******************************************************************************
 *
 *  File:         bsf_heltec_wireless_paper.h
 *
 *  Description:  Board Support File for Heltec Wireless Paper
 *                (ESP32-S3FN8 + SX1262, 2.13" 250x122 e-paper, CP2102 USB-UART).
 *
 *                Display: e-paper via heltec-eink-modules on its own SPI bus (HSPI),
 *                powered through Vext (GPIO45, active LOW). The panel differs by board
 *                revision (sticker on the back), set EPAPER_PANEL in platformio.ini:
 *                  V1.0          EInkDisplay_WirelessPaperV1     (DEPG0213BNS800)
 *                  V1.1          EInkDisplay_WirelessPaperV1_1   (LCMEN2R13EFC1)
 *                  V1.1.1 / V1.2 EInkDisplay_WirelessPaperV1_2   (E0213A367)
 *
 *                Radio: SX1262 without external PA, TCXO 1.8 V on DIO3, DIO2 as RF switch.
 *
 *                CONNECTIONS AND PIN DEFINITIONS:
 *
 *                SPI/LoRa            GPIO          E-paper (HSPI)   GPIO
 *                ---                 ----          ---              ----
 *                NSS   <――――――――――>   8            SDI   <――――>     2
 *                SCK   <――――――――――>   9            CLK   <――――>     3
 *                MOSI  <――――――――――>  10            CS    <――――>     4
 *                MISO  <――――――――――>  11            DC    <――――>     5
 *                RST   <――――――――――>  12            RST   <――――>     6
 *                BUSY  <――――――――――>  13            BUSY  <――――>     7
 *                DIO1  <――――――――――>  14            Vext  <――――>    45 (LOW = on)
 *                LED   <――――――――――>  18            PRG button        0
 *                Battery ADC          20 (enable via ADC_CTRL 19, not used yet)
 *
 *  Identifiers:  PlatformIO board: esp32-s3-devkitc-1 (8 MB flash, no PSRAM)
 *
 ******************************************************************************/

#pragma once

#ifndef BSF_HELTEC_WIRELESS_PAPER_H_
#define BSF_HELTEC_WIRELESS_PAPER_H_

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
#include "Arduino.h"

#ifndef USE_EPAPER
#error "Heltec Wireless Paper: build with USE_EPAPER (the board has no U8x8 display)"
#endif

#define DEVICEID_DEFAULT "heltec-wireless-paper" // Default deviceid value

#define HELTEC_PAPER_LORA_NSS 8
#define HELTEC_PAPER_LORA_SCK 9
#define HELTEC_PAPER_LORA_MOSI 10
#define HELTEC_PAPER_LORA_MISO 11
#define HELTEC_PAPER_LORA_RST 12
#define HELTEC_PAPER_LORA_BUSY 13
#define HELTEC_PAPER_LORA_DIO1 14
#define HELTEC_PAPER_LED 18

#ifndef HELTEC_PAPER_TCXO_VOLTAGE
#define HELTEC_PAPER_TCXO_VOLTAGE 1.8
#endif

// SX126x: RadioLib 7.x closes SF12 Rx windows too early (RadioLib #1806, fixed in 8.0),
// see bsf_ttgo_t_beam_1w.h. Remove when moving to RadioLib 8.x.
#define LORAWAN_SCAN_GUARD 200

#endif // BSF_HELTEC_WIRELESS_PAPER_H_
