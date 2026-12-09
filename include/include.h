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
#include "esp_idf_version.h"
#if ESP_IDF_VERSION_MAJOR >= 5
#include "esp_chip_info.h"
#include "esp_netif.h"
#endif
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
#include BSFILE // Include Board Support File
#include "../keyfiles/lorawan-keys.h"

#ifndef WIFI_PASSWORD
#warning "WIFI_PASSWORD not defined in keyfiles/lorawan-keys.h: the access point is OPEN"
#define WIFI_PASSWORD NULL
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
#include "parsers.h"
#include "radiolib-helpers.h"
#include "mqtt.h"

#endif
