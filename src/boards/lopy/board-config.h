#pragma once
/*******************************************************************************
 *  Pycom LoPy (ESP32 + SX1272) and LoPy4 (SX1276: build with -D RADIO_SX1276).
 *  PlatformIO board: lopy.
 *
 *  Based on the LMIC-node board support file (Copyright (c) 2021 Leonel Lopes
 *  Parente, MIT License).
 *
 *  No USB: flash and monitor through a USB-UART adapter on RX (pin '0', GPIO3) and
 *  TX (pin '1', GPIO1). For the bootloader, pull GPIO0 (pin '2') to GND during reset.
 *  Power the board on Vin (3.5-5.5 V); the 3.3V pin is an output. LoRa transmissions
 *  draw current peaks that brown out a weak supply: a few hundred uF across Vin/GND help.
 *
 *  The onboard LED is a WS2812 (not supported). An optional SSD1306 OLED goes on the
 *  variant's I2C pins (SDA 12, SCL 13).
 *
 *  LoRa                GPIO
 *  MOSI  <――――――――――>  27
 *  MISO  <――――――――――>  19
 *  SCK   <――――――――――>   5
 *  NSS   <――――――――――>  17
 *  RST                  -
 *  DIO0/1/2 <―――――――>  23 (all three via diodes)
 ******************************************************************************/

#define DEVICEID_DEFAULT "lopy"

#define BOARD_LORA_MOSI 27
#define BOARD_LORA_MISO 19
#define BOARD_LORA_SCK 5
#define BOARD_LORA_NSS 17
#define BOARD_LORA_DIO 23
