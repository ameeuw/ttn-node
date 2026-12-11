#ifdef BOARD_TTGO
#include "radiolib-node.h"

// TTGO LoRa32 v2.x (SX1276): NSS 18, DIO0 26, DIO1 33, RST 23.
// v2.1 (T3 v1.6, ESP32-PICO-D4): RST and DIO1 are wired on the PCB.
// v2.0: RST is not connected (driving GPIO23 is harmless) and DIO1 must be hand-wired to
// GPIO33 (see bsf_ttgo_lora32_v2.h).
SX127xDio1Irq<SX1276> radioModule = new Module(18, 26, 23, 33);
Node lorawanNode(&radioModule, &EU868);

#ifdef USE_SERIAL
SerialPort_t &serial = Serial;
#endif

#ifdef USE_LED
EasyLed led(LED_BUILTIN, EasyLed::ActiveLevel::Low);
#endif

#ifdef USE_DISPLAY
// SSD1306 OLED (no reset) using hardware I2C.
U8X8_SSD1306_128X64_NONAME_HW_I2C displayImpl(/*rst*/ U8X8_PIN_NONE, /*scl*/ SCL, /*sda*/ SDA);
Display_t &display = displayImpl;
#endif

bool boardInit(InitType initType)
{
    switch (initType)
    {
    case InitType::Hardware:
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
    ConfigLoRa_t config; // LoRaWANNode reconfigures frequency, SF, sync word and power itself
    config.frequency = RADIOLIB_UNIT_KILO(868100);
    return radioModule.begin(config);
}

#endif // BOARD_TTGO
