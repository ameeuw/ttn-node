#ifdef BOARD_HELTEC_PAPER
#include "radiolib-node.h"

SX1262 radioModule = new Module(HELTEC_PAPER_LORA_NSS, HELTEC_PAPER_LORA_DIO1, HELTEC_PAPER_LORA_RST, HELTEC_PAPER_LORA_BUSY);
LoRaWANNode lorawanNode(&radioModule, &EU868);

#ifdef USE_SERIAL
SerialPort_t &serial = Serial; // UART0 via CP2102
#endif

#ifdef USE_LED
EasyLed led(HELTEC_PAPER_LED, EasyLed::ActiveLevel::High);
#endif

#ifdef USE_DISPLAY
EPaperConsole displayImpl;
Display_t &display = displayImpl;
#endif

bool boardInit(InitType initType)
{
    switch (initType)
    {
    case InitType::Hardware:
        // The e-paper panel uses HSPI (set up by its driver); the radio gets the default bus.
        SPI.begin(HELTEC_PAPER_LORA_SCK, HELTEC_PAPER_LORA_MISO, HELTEC_PAPER_LORA_MOSI);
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
    // DIO2 is enabled as RF switch by SX126x::begin().
    return radioModule.begin(868.1, 125.0, 9, 7, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, 10, 8, HELTEC_PAPER_TCXO_VOLTAGE, false);
}

#endif // BOARD_HELTEC_PAPER
