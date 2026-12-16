#ifndef GPS_MOVE_H_
#define GPS_MOVE_H_

// Minimum distance before a GPS uplink ("distance moved"), with a heartbeat.
// Pure functions without Arduino dependencies: unit tested natively (test/test_gps_move,
// `pio test -e native`).

#include <math.h>
#include <stdint.h>

// Fixes with a worse HDOP do not count as movement (consumer receivers wander tens of
// metres then); the heartbeat still sends them.
#ifndef GPS_MOVE_MAX_HDOP
#define GPS_MOVE_MAX_HDOP 5.0f
#endif

enum GpsUplinkReason : uint8_t
{
    GPS_UPLINK_SKIP,      // not moved far enough, heartbeat not due
    GPS_UPLINK_ALWAYS,    // minimum distance off: every interval
    GPS_UPLINK_FIRST,     // no position sent since boot
    GPS_UPLINK_MOVED,     // at least minDistance from the last sent position
    GPS_UPLINK_HEARTBEAT, // nothing sent for maxSilence s
};

// Great-circle distance in metres (haversine, mean earth radius).
inline float gpsDistanceM(double lat1, double lng1, double lat2, double lng2)
{
    const double R = 6371008.8, RAD = M_PI / 180.0;
    double dLat = (lat2 - lat1) * RAD, dLng = (lng2 - lng1) * RAD;
    double a = sin(dLat / 2) * sin(dLat / 2) + cos(lat1 * RAD) * cos(lat2 * RAD) * sin(dLng / 2) * sin(dLng / 2);
    if (a > 1)
        a = 1;
    return (float)(2 * R * asin(sqrt(a)));
}

// Whether a due GPS payload (interval elapsed, fix outside the geofences) is sent.
//   minDistanceM  0 = off (every interval, as without this rule)
//   maxSilenceS   heartbeat: send anyway after this many s without an uplink, 0 = never
//   haveSent      a position was sent since boot (distanceM/silentS are valid)
//   distanceM     from the last sent position to the current one
//   hdop          of the current fix, NaN = unknown (accepted)
//   silentS       s since the last uplink of this payload
inline GpsUplinkReason gpsUplinkDecision(uint32_t minDistanceM, uint32_t maxSilenceS, bool haveSent,
                                         float distanceM, float hdop, uint32_t silentS)
{
    if (minDistanceM == 0)
        return GPS_UPLINK_ALWAYS;
    if (!haveSent)
        return GPS_UPLINK_FIRST;
    if (distanceM >= (float)minDistanceM && !(hdop > GPS_MOVE_MAX_HDOP))
        return GPS_UPLINK_MOVED;
    if (maxSilenceS && silentS >= maxSilenceS)
        return GPS_UPLINK_HEARTBEAT;
    return GPS_UPLINK_SKIP;
}

inline const char *gpsUplinkReasonName(GpsUplinkReason r)
{
    static const char *const NAMES[] = {"skip", "always", "first", "moved", "heartbeat"};
    return r <= GPS_UPLINK_HEARTBEAT ? NAMES[r] : "?";
}

#endif
