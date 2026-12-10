#ifdef BOARD_TBEAM
#include "radiolib-node.h"

// TTGO T-Beam (SX1276): NSS 18, DIO0 26, RST 23, DIO1 33
SX1276 radioModule = new Module(18, 26, 23, 33);
LoRaWANNode lorawanNode(&radioModule, &EU868);

#ifdef USE_SERIAL
SerialPort_t &serial = Serial;
#endif

#ifdef USE_LED
#error "Invalid option: USE_LED. Onboard WS2812 RGB LED is currently not supported."
#endif

#ifdef USE_DISPLAY
// SSD1306 OLED (no reset) on the default I2C pins (shared with the AXP PMU).
U8X8_SSD1306_128X64_NONAME_HW_I2C displayImpl(/*rst*/ U8X8_PIN_NONE, /*scl*/ SCL, /*sda*/ SDA);
Display_t &display = displayImpl;
#endif

bool boardInit(InitType initType)
{
    // InitType::Hardware        Must be called at start of setup() before anything else.
    // InitType::PostInitSerial  Must be called after initSerial() before other initializations.
    switch (initType)
    {
    case InitType::Hardware:
        // Radio power (LDO2/ALDO2) is switched on by setup_axp() in main.cpp.
        SPI.begin(); // variant defaults: SCK 5, MISO 19, MOSI 27, SS 18
        radio = &radioModule;
        node = &lorawanNode;
        break;

    case InitType::PostInitSerial:
        break;
    }
    return true;
}

int16_t boardRadioBegin()
{
    // SX127x LoRa defaults; LoRaWANNode reconfigures frequency/SF/sync word itself.
    return radioModule.begin(868.1, 125.0, 9, 7, RADIOLIB_SX127X_SYNC_WORD, 10, 8, 0);
}

#endif // BOARD_TBEAM
