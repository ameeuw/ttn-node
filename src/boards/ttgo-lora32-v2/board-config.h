#pragma once
/*******************************************************************************
 *  LilyGO TTGO LoRa32 v2.x (ESP32 + SX1276, SSD1306 OLED). PlatformIO board:
 *  ttgo-lora32-v2.
 *
 *  Based on the LMIC-node board support file (Copyright (c) 2021 Leonel Lopes
 *  Parente, MIT License).
 *
 *  v2.1 (T3 v1.6, ESP32-PICO-D4): RST and DIO1 are wired on the PCB.
 *  v2.0: RST is not connected (driving GPIO23 is harmless) and
 *        ██ DIO1 MUST BE HAND-WIRED TO GPIO33 ██ (the LoRaWAN stack needs RxTimeout).
 *
 *  The LED shares its pin with I2C SCL: USE_LED and USE_DISPLAY exclude each other.
 *
 *  SPI/LoRa            GPIO            I2C (OLED)          GPIO
 *  MOSI  <――――――――――>  27              SDA   <――――――――――>  21
 *  MISO  <――――――――――>  19              SCL   <――――――――――>  22 (LED, active low)
 *  SCK   <――――――――――>   5
 *  NSS   <――――――――――>  18
 *  RST   <――――――――――>  23 (v2.1 only)
 *  DIO0  <――――――――――>  26
 *  DIO1  <――――――――――>  33 (v2.0: hand-wired)
 ******************************************************************************/

#define DEVICEID_DEFAULT "ttgo-lora32-v2"

#define BOARD_LORA_NSS 18
#define BOARD_LORA_DIO0 26
#define BOARD_LORA_RST 23
#define BOARD_LORA_DIO1 33

#define BOARD_LED_PIN 22
#define BOARD_LED_ACTIVE_LEVEL EasyLed::ActiveLevel::Low

#if defined(USE_DISPLAY) && defined(USE_LED)
#error "TTGO LoRa32: USE_DISPLAY and USE_LED cannot be used together (LED is on I2C SCL)"
#endif
