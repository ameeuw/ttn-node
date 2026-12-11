#pragma once
/*******************************************************************************
 *  LilyGO TTGO T-Beam v1.x (ESP32 + SX1276, AXP192 or AXP2101 PMU, NEO-6M/M8N GPS,
 *  optional SSD1306 OLED). PlatformIO board: ttgo-t-beam.
 *
 *  Based on the LMIC-node board support file (Copyright (c) 2021 Leonel Lopes
 *  Parente, MIT License).
 *
 *  The PMU switches the supplies: LoRa (LDO2/ALDO2), GPS (LDO3/ALDO3) and the OLED
 *  header (DCDC1). setup_axp() in power.cpp switches them on.
 *
 *  SPI/LoRa            GPIO            I2C (PMU, OLED)     GPIO
 *  MOSI  <――――――――――>  27              SDA   <――――――――――>  21
 *  MISO  <――――――――――>  19              SCL   <――――――――――>  22
 *  SCK   <――――――――――>   5              PMU IRQ <――――――――>  35
 *  NSS   <――――――――――>  18
 *  RST   <――――――――――>  23              GPS (ESP32 side)    GPIO
 *  DIO0  <――――――――――>  26              RX    <――――――――――>  34
 *  DIO1  <――――――――――>  33              TX    <――――――――――>  12
 *  DIO2  <――――――――――>  32
 ******************************************************************************/

#define DEVICEID_DEFAULT "ttgo-tbeam"

#define BOARD_LORA_NSS 18
#define BOARD_LORA_DIO0 26
#define BOARD_LORA_RST 23
#define BOARD_LORA_DIO1 33

#define HAS_AXP_PMU
#define AXP_SDA 21
#define AXP_SCL 22
#define AXP_IRQ 35

#define HAS_GPS
#define GPS_RX 34
#define GPS_TX 12
