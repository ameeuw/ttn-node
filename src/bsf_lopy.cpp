#if defined(BOARD_LOPY) || defined(BOARD_DEV)
#include "radiolib-node.h"

// Pycom LoPy (SX1272) / LoPy4 (SX1276): NSS 17, RST not connected,
// DIO0/1/2 are wired (via diodes) to the single GPIO23.
#if defined(RADIO_SX1272)
SX127xDio1Irq<SX1272> radioModule = new Module(17, 23, RADIOLIB_NC, 23);
#else
SX127xDio1Irq<SX1276> radioModule = new Module(17, 23, RADIOLIB_NC, 23);
#endif
Node lorawanNode(&radioModule, &EU868);

#ifdef USE_SERIAL
SerialPort_t &serial = Serial;
#endif

#ifdef USE_LED
#error "Invalid option: USE_LED. Onboard WS2812 RGB LED is currently not supported."
#endif

#ifdef USE_DISPLAY
// Optional external SSD1306 OLED (no reset) using hardware I2C.
U8X8_SSD1306_128X64_NONAME_HW_I2C displayImpl(/*rst*/ U8X8_PIN_NONE, /*scl*/ SCL, /*sda*/ SDA);
Display_t &display = displayImpl;
#endif

bool boardInit(InitType initType)
{
    switch (initType)
    {
    case InitType::Hardware:
        // Non-standard SPI pins for the LoRa module. These are remembered if any
        // library later calls SPI.begin() without parameters.
        SPI.begin(5, 19, 27, 17);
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
    ConfigLoRa_t config; // LoRaWANNode reconfigures frequency, SF, sync word and power itself
    config.frequency = RADIOLIB_UNIT_KILO(868100);
    return radioModule.begin(config);
}

#endif // BOARD_LOPY || BOARD_DEV
