#include <include.h>
#include "config.h"
#include "web.h"

// Task definitions
void statusTask(void *parameter);

void initTasks(void)
{

  xTaskCreatePinnedToCore(
      statusTask,    /* Task function. */
      "Status Task", /* String with name of task. */
      10000,         /* Stack size in words. */
      NULL,          /* Parameter passed as input of the task */
      1,             /* Priority of the task. */
      &StatusTask,   /* Task handle. */
      1              /* Pinned CPU core. */
  );
}

void listDir(fs::FS &fs, const char *dirname, uint8_t levels)
{
  Serial.printf("Listing directory: %s\n", dirname);

  File root = fs.open(dirname);
  if (!root)
  {
    Serial.println("Failed to open directory");
    return;
  }
  if (!root.isDirectory())
  {
    Serial.println("Not a directory");
    return;
  }

  File file = root.openNextFile();
  while (file)
  {
    if (file.isDirectory())
    {
      Serial.print("  DIR : ");
      Serial.println(file.name());
      if (levels)
      {
        listDir(fs, file.name(), levels - 1);
      }
    }
    else
    {
      Serial.print("  FILE: ");
      Serial.print(file.name());
      Serial.print("  SIZE: ");
      Serial.println(file.size());
    }
    file = root.openNextFile();
  }
}

void initFS()
{

  // Initialize SPIFFS
  if (!LittleFS.begin(true))
  {
    Serial.println("LittleFS Mount Failed");
  }
  else
  {
    Serial.println("Mounted LittleFS");
    listDir(LittleFS, "/", 0);
  }

#ifdef USE_SD

#define SCK 14
#define MISO 02
#define MOSI 15
#define CS 13
  SPIClass spi = SPIClass(VSPI);
  spi.begin(SCK, MISO, MOSI, CS);

  if (!SD.begin(CS, spi, 80000000))
  {
    Serial.println("Card Mount Failed");
    return;
  }
  uint8_t cardType = SD.cardType();

  if (cardType == CARD_NONE)
  {
    Serial.println("No SD card attached");
    return;
  }

  Serial.print("SD Card Type: ");
  if (cardType == CARD_MMC)
  {
    Serial.println("MMC");
  }
  else if (cardType == CARD_SD)
  {
    Serial.println("SDSC");
  }
  else if (cardType == CARD_SDHC)
  {
    Serial.println("SDHC");
  }
  else
  {
    Serial.println("UNKNOWN");
  }

  uint64_t cardSize = SD.cardSize() / (1024 * 1024);
  Serial.printf("SD Card Size: %lluMB\n", cardSize);

  listDir(SD, "/", 0);
#endif // USE_SD
}

#ifdef USE_RTC
RTC_DS1307 rtc;

time_t time_provider()
{
  return rtc.now().unixtime();
}
#endif // USE_RTC

// Access point (always) + station (if configured). The AP keeps the captive portal
// available; with station mode the UI is also reachable at http://<hostname>.local.
static void initWiFi()
{
  WiFi.persistent(false);
  WiFi.setHostname(nodeConfig.hostname.c_str());
  bool sta = nodeConfig.staSsid.length() > 0;
  WiFi.mode(sta ? WIFI_AP_STA : WIFI_AP);

  const char *apPassword = nodeConfig.apPassword.length() ? nodeConfig.apPassword.c_str() : NULL;
  if (!apPassword)
    Serial.println(F("WARNING: access point is open (chosen in Settings > WiFi)"));
  // Channels 1-11 only: ESP-IDF 5's default "world" country code rejects 12/13 (softAP()
  // then fails). In AP+STA mode the AP follows the station's channel.
  WiFi.softAP(nodeConfig.apSsid.c_str(), apPassword, nodeConfig.apChannel, false, 10);
  Serial.printf("WiFi AP '%s' at %s\n", nodeConfig.apSsid.c_str(), WiFi.softAPIP().toString().c_str());
  if (apPassword && nodeConfig.apPasswordGenerated)
  {
    // Generated on first boot (loadConfig()): the way in for a new board, together with setup
    // mode below. Shown until it is changed in Settings > WiFi; the STA IP replaces it on the display.
    Serial.printf("WiFi AP password: %s\n", apPassword);
#ifdef USE_DISPLAY
    display.clearLine(ROW_3);
    display.setCursor(COL_0, ROW_3);
    display.print(F("AP:"));
    display.print(apPassword);
#endif
  }
  if (!authEnabled())
    Serial.println(F("Setup mode: no admin password set. Web UI/API only via the access point, MQTT broker closed."));

  if (sta)
  {
    WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info)
                 {
                   if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP)
                   {
                     Serial.printf("WiFi station connected: http://%s/ (http://%s.local/)\n",
                                   WiFi.localIP().toString().c_str(), nodeConfig.hostname.c_str());
#ifdef USE_DISPLAY
                     display.clearLine(ROW_3);
                     display.setCursor(COL_0, ROW_3);
                     display.print(WiFi.localIP().toString());
#endif
                   }
                   else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED)
                   {
                     Serial.println(F("WiFi station disconnected, retrying"));
                   } });
    WiFi.setAutoReconnect(true);
    WiFi.begin(nodeConfig.staSsid.c_str(), nodeConfig.staPassword.c_str());
    Serial.printf("WiFi station: connecting to '%s'\n", nodeConfig.staSsid.c_str());
  }

  if (!MDNS.begin(nodeConfig.hostname.c_str()))
    Serial.println(F("Error setting up MDNS responder!"));
  else
    MDNS.addService("http", "tcp", 80);
}

void setup()
{
  serial.begin(MONITOR_SPEED);
  loadConfig();
  payloadsInit();

#ifdef HAS_AXP_PMU
  startup_axp();
  axp_print();
  delay(3000);
  setup_axp();
  powerUpdate();
#endif // HAS_AXP_PMU

#ifdef USE_RTC
  // Only use the RTC as time source if it answers: a missing RTC would otherwise
  // overwrite time from GPS/network every few seconds with garbage.
  if (!rtc.begin())
  {
    Serial.println("Couldn't find RTC (time comes from GPS/network instead)");
  }
  else
  {
  Serial.println("RTC found");
  setSyncProvider(time_provider); // sets Time Library to RTC time
  setSyncInterval(5);

  if (!rtc.isrunning())
  {
    Serial.println("RTC is NOT running, let's set the time!");
    // Set the RTC to the date & time this sketch was compiled
    rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
  }
  else
  {
    Serial.println("RTC is running");
  }
  delay(1000);
  DateTime now = rtc.now();
  Serial.println(String("Time:\t") + now.timestamp(DateTime::TIMESTAMP_FULL));
  }
#endif
  initFS();

  initRadioLib(); // board init (display, serial header) before WiFi so the IP can be shown
#ifdef HAS_GPS
  initGps();
#endif
  initWiFi();
  initWeb();
  initMqtt();
  initHelperTasks();
  initTasks();
}

void loop()
{
  webLoop();
}

void statusTask(void *parameter)
{
  // Housekeeping on independent schedules (seconds since boot):
  //  - WiFi client registry every 30 s
  //  - MQTT status every Settings > MQTT > status interval (0 = off)
  //  - Tasmota time sync every 180 s (GPS runs in its own task, gps.cpp)
  //  - power/battery snapshot every POWER_UPDATE_S (PMU on I2C, only read here)
  //  - configurable payloads with gps/interval sources (payloads.cpp), checked every second
  uint32_t lastRegistry = 0, lastStatus = 0, lastTimeSync = 0, lastPower = 0;
  bool first = true;

  while (true)
  {
    uint32_t nowS = millis() / 1000;

    if (first || nowS - lastRegistry >= 30)
    {
      lastRegistry = nowS;
      updateClientRegistry();
    }

    if (nowS - lastPower >= POWER_UPDATE_S)
    {
      lastPower = nowS;
      powerUpdate();
    }

    uint32_t interval = nodeConfig.statusIntervalS;
    if (statusRequested || (interval && (first || nowS - lastStatus >= interval)))
    {
      statusRequested = false;
      lastStatus = nowS;
      publishStatusMessage();
    }

    if (first || nowS - lastTimeSync >= 180)
    {
      lastTimeSync = nowS;
      updateNodeTime();
    }

    payloadsTick();

    first = false;
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
