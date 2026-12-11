#pragma once
/*******************************************************************************
 *  Heltec Wireless Paper (ESP32-S3FN8 + SX1262, 2.13" 250x122 e-paper, CP2102 USB-UART).
 *  PlatformIO board: esp32-s3-devkitc-1 (8 MB flash, no PSRAM).
 *
 *  Display: e-paper via heltec-eink-modules on its own SPI bus (HSPI),
 *  powered through Vext (GPIO45, active LOW). The panel differs by board
 *  revision (sticker on the back), set EPAPER_PANEL (default V1.1):
 *    V1.0          EInkDisplay_WirelessPaperV1     (DEPG0213BNS800)
 *    V1.1          EInkDisplay_WirelessPaperV1_1   (LCMEN2R13EFC1)
 *    V1.1.1 / V1.2 EInkDisplay_WirelessPaperV1_2   (E0213A367)
 *
 *  Radio: SX1262 without external PA, TCXO 1.8 V on DIO3, DIO2 as RF switch.
 *
 *  SPI/LoRa            GPIO          E-paper (HSPI)   GPIO
 *  ---                 ----          ---              ----
 *  NSS   <――――――――――>   8            SDI   <――――>     2
 *  SCK   <――――――――――>   9            CLK   <――――>     3
 *  MOSI  <――――――――――>  10            CS    <――――>     4
 *  MISO  <――――――――――>  11            DC    <――――>     5
 *  RST   <――――――――――>  12            RST   <――――>     6
 *  BUSY  <――――――――――>  13            BUSY  <――――>     7
 *  DIO1  <――――――――――>  14            Vext  <――――>    45 (LOW = on)
 *  LED   <――――――――――>  18            PRG button        0
 *  Battery ADC          20 (enable via ADC_CTRL 19, not used yet)
 ******************************************************************************/

#define DEVICEID_DEFAULT "heltec-wireless-paper"

#define USE_EPAPER
#ifndef EPAPER_PANEL
#define EPAPER_PANEL EInkDisplay_WirelessPaperV1_1
#endif

#define BOARD_LORA_NSS 8
#define BOARD_LORA_SCK 9
#define BOARD_LORA_MOSI 10
#define BOARD_LORA_MISO 11
#define BOARD_LORA_RST 12
#define BOARD_LORA_BUSY 13
#define BOARD_LORA_DIO1 14

#define BOARD_LED_PIN 18
#define BOARD_LED_ACTIVE_LEVEL EasyLed::ActiveLevel::High

#ifndef RADIO_TCXO_VOLTAGE
#define RADIO_TCXO_VOLTAGE Voltage1V8 // RadioLibTCXOVoltage_t
#endif
