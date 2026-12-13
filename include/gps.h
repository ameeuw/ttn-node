#pragma once
#include <Arduino.h>
#include <TinyGPS++.h>
#include "board-config.h"
#include "include.h"
#include "gps-move.h"

// GPS (boards with HAS_GPS): a task reads the receiver continuously, keeps a status
// snapshot (getGpsStatus / /api/status/gps) and sets the clock from GPS time (UTC).
// Position uplinks are payload definitions with source "gps" (payloads.h); they are
// only sent with a fix outside the geofences and, with a minimum distance set
// (Settings > GPS, nodeConfig.gpsMinDistanceM), only after moving that far from the last
// sent position or when the heartbeat (nodeConfig.gpsMaxSilenceS) is due (gps-move.h).

#if defined(HAS_GPS) && (!defined(GPS_RX) || !defined(GPS_TX))
#error "HAS_GPS needs GPS_RX and GPS_TX (ESP32-side UART pins) in board-config.h"
#endif
#ifndef GPS_BAUD
#define GPS_BAUD 9600
#endif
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

// Position of the last GPS payload handed to the LoRaWAN task (any gps payload)
struct GpsSentPosition
{
    bool valid;     // false = nothing sent since boot
    double lat, lng;
    uint32_t ms;    // millis() when it was handed to the LoRaWAN task
    time_t time;    // UTC, 0 = unknown
};

#ifdef HAS_GPS
void initGps();
GpsStatus getGpsStatus();
TaskHandle_t gpsTaskHandle();
// 1-based index of the geofence containing the position, 0 = none
uint8_t gpsInGeofence(double lat, double lng);
void gpsSetSentPosition(double lat, double lng);
GpsSentPosition gpsSentPosition();
#endif
