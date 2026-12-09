#include "gps.h"

#ifdef HAS_GPS
#include "status.h"

static TinyGPSPlus gps;
static HardwareSerial serialGPS(1);
static TaskHandle_t GpsTask = NULL;
static GpsStatus snapshot = {};
static portMUX_TYPE gpsMux = portMUX_INITIALIZER_UNLOCKED;

GpsStatus getGpsStatus()
{
    taskENTER_CRITICAL(&gpsMux);
    GpsStatus copy = snapshot;
    taskEXIT_CRITICAL(&gpsMux);
    return copy;
}

static uint8_t inGeofence(double lat, double lng)
{
    for (size_t i = 0; i < sizeof(geofence) / sizeof(Geofence); i++)
        if (TinyGPSPlus::distanceBetween(lat, lng, geofence[i].lat, geofence[i].lng) < geofence[i].radius)
            return i + 1;
    return 0;
}

// Set the device clock from GPS (UTC) when it is off by more than 2 s.
static bool syncClock()
{
    if (!gps.date.isValid() || !gps.time.isValid() || gps.time.age() > 1500 || gps.date.year() < 2021)
        return false;
    tmElements_t tm;
    tm.Year = CalendarYrToTm(gps.date.year());
    tm.Month = gps.date.month();
    tm.Day = gps.date.day();
    tm.Hour = gps.time.hour();
    tm.Minute = gps.time.minute();
    tm.Second = gps.time.second();
    time_t utc = makeTime(tm) + gps.time.age() / 1000;
    if (labs((long)(now() - utc)) > 2)
    {
        setTime(utc);
        Serial.printf("GPS: clock set to %lu (UTC)\n", (unsigned long)utc);
    }
    return true;
}

static void queuePositionUplink(const GpsStatus &s)
{
    if (inGeofence(s.lat, s.lng))
        return;
    // 6 decimals (~0.1 m); String(double) would round to 2 (~1 km)
    String payload = "{\"latitude\": " + String(s.lat, 6) +
                     ", \"longitude\": " + String(s.lng, 6) +
                     ", \"altitude\": " + String(s.altM, 1) +
                     ", \"speed\": " + String(s.speedKmh, 1) + "}";
    handlePayloadAndQueueUplink<gpsStruct>(payload.c_str());
}

static void gpsTask(void *)
{
    uint32_t lastUpdate = 0, lastChars = 0, lastCharsMs = 0, lastUplink = 0;
    while (true)
    {
        while (serialGPS.available() > 0)
            gps.encode(serialGPS.read());

        uint32_t nowMs = millis();
        if (nowMs - lastUpdate >= 1000)
        {
            lastUpdate = nowMs;
            if (gps.charsProcessed() != lastChars)
            {
                lastChars = gps.charsProcessed();
                lastCharsMs = nowMs;
            }

            GpsStatus s = getGpsStatus();
            s.present = lastCharsMs && nowMs - lastCharsMs < 5000;
            s.fix = gps.location.isValid() && gps.location.age() < GPS_FIX_MAX_AGE_MS;
            if (s.fix)
            {
                s.lat = gps.location.lat();
                s.lng = gps.location.lng();
                s.altM = gps.altitude.isValid() ? gps.altitude.meters() : NAN;
                s.speedKmh = gps.speed.isValid() ? gps.speed.kmph() : NAN;
                s.courseDeg = gps.course.isValid() ? gps.course.deg() : NAN;
                s.lastFixMs = nowMs - gps.location.age();
            }
            s.satellites = gps.satellites.isValid() ? gps.satellites.value() : 0;
            s.hdop = gps.hdop.isValid() ? gps.hdop.hdop() : NAN;
            s.charsProcessed = gps.charsProcessed();
            s.sentencesWithFix = gps.sentencesWithFix();
            s.failedChecksums = gps.failedChecksum();
            if (syncClock())
                s.clockSynced = true;
            if (s.fix)
                s.lastFixTime = deviceTimeOrZero();

            taskENTER_CRITICAL(&gpsMux);
            snapshot = s;
            taskEXIT_CRITICAL(&gpsMux);

            if (s.fix && (lastUplink == 0 || nowMs - lastUplink >= GPS_UPLINK_INTERVAL_S * 1000UL))
            {
                lastUplink = nowMs;
                queuePositionUplink(s);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50)); // 9600 baud = ~960 B/s; the UART buffer holds far more than 50 ms
    }
}

void initGps()
{
#ifdef AXP
    axp_gps(1); // T-Beam: GPS supply from the PMU (3.0 V)
#endif
    gpio_hold_dis((gpio_num_t)GPS_TX); // older firmware held this pin to power the module down
    serialGPS.setRxBufferSize(1024);
    serialGPS.begin(GPS_BAUD, SERIAL_8N1, GPS_RX, GPS_TX);
    xTaskCreatePinnedToCore(gpsTask, "GPS Task", 4096, NULL, 1, &GpsTask, 1);
    Serial.printf("GPS: UART RX %d TX %d @ %d baud\n", GPS_RX, GPS_TX, GPS_BAUD);
}

TaskHandle_t gpsTaskHandle() { return GpsTask; }

#endif // HAS_GPS
