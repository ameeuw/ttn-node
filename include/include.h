#ifndef include_h
#define include_h

/*
**************************************************
*              Arduino Libraries
**************************************************
*/

#include <Arduino.h>
#include <PicoMQTT.h>
#include <PicoWebsocket.h>

#include "esp_wifi.h"
#include "esp_chip_info.h"
#include "esp_netif.h"
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

#include <TinyGPS++.h>

#include <AsyncTCP.h>
#include <DNSServer.h>
#include "FS.h"
#ifdef USE_SD
#include <SD.h>
#endif // USE_SD
#include <LittleFS.h>
#include <ESPAsyncWebServer.h>
// #include <AsyncElegantOTA.h>

#ifdef USE_RTC
#include "RTClib.h"
#endif

#include "TimeLib.h"

#include <RadioLib.h>

#ifdef USE_LED
#include "EasyLed.h"
#endif

/*
**************************************************
*              Typedefinitions
**************************************************
*/
#include <typedef.h>
#include "board.h" // board interface + src/boards/<name>/board-config.h
#ifdef LORAWAN_KEYS_FILE // keyfiles/lorawan-keys-<env>.h, see extra_script.py
#include LORAWAN_KEYS_FILE
#else
#include "../keyfiles/lorawan-keys.h"
#endif

/*
**************************************************
*              Components
**************************************************
*/
#include "power.h"
#include "gps.h"
#include "utils.h"
#include "radiolib-node.h"
#include "http-helpers.h"
#include "payloads.h"
#include "radiolib-helpers.h"
#include "mqtt.h"
#include "config.h"
#include "status.h"
#include "web.h"

#endif
