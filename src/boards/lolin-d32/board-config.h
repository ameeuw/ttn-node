#pragma once
/*******************************************************************************
 *  WEMOS LOLIN D32 (ESP32, no radio). PlatformIO board: lolin_d32.
 *
 *  For web UI and MQTT development without LoRa hardware: LoRaWAN stays off.
 *  An optional SSD1306 OLED goes on the variant's I2C pins (SDA 21, SCL 22).
 ******************************************************************************/

#define DEVICEID_DEFAULT "lolin-d32"

#define NO_RADIO

#define BOARD_LED_PIN 5
#define BOARD_LED_ACTIVE_LEVEL EasyLed::ActiveLevel::Low
