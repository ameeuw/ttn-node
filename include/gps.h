#pragma once
#include <Arduino.h>
#include <TinyGPS++.h>
#include "include.h"

// GPS (boards with HAS_GPS): a task reads the receiver continuously, keeps a status
// snapshot (getGpsStatus / /api/status/gps), sets the clock from GPS time (UTC) and
// queues a position uplink (fPort 15, gpsStruct) every GPS_UPLINK_INTERVAL_S while a
// fix is available outside the geofences.

#ifndef GPS_RX // board files may override (ESP32-side UART pins)
#define GPS_RX 34
#define GPS_TX 12
#endif
#ifndef GPS_BAUD
#define GPS_BAUD 9600
#endif
#define GPS_UPLINK_INTERVAL_S 180
#define GPS_FIX_MAX_AGE_MS 5000 // older location data counts as "no fix"

// Locations excluded from position uplinks (e.g. home)
struct Geofence
{
    double lat;
    double lng;
    u_int radius;
};

const struct Geofence geofence[] = {
    {52.01910, 8.53100, 10000},  // Bielefeld
    {52.51704, 13.38886, 15000}, // Berlin
    {48.77845, 9.18001, 5000}    // Stuttgart
};

struct GpsStatus
{
    bool present;        // receiver sends data (NMEA characters seen in the last 5 s)
    bool fix;            // valid location not older than GPS_FIX_MAX_AGE_MS
    double lat, lng;     // degrees (last known position if !fix)
    double altM;
    double speedKmh;
    double courseDeg;
    uint32_t satellites;
    double hdop;
    uint32_t lastFixMs;  // millis() of the last valid location, 0 = never
    time_t lastFixTime;  // UTC of the last valid location, 0 = unknown
    uint32_t charsProcessed;
    uint32_t sentencesWithFix;
    uint32_t failedChecksums;
    bool clockSynced;    // device clock was set from GPS
};

#ifdef HAS_GPS
void initGps();
GpsStatus getGpsStatus();
TaskHandle_t gpsTaskHandle();
#endif
