#include "radiolib-node.h"

SX1262 radioModule = new Module(BOARD_LORA_NSS, BOARD_LORA_DIO1, BOARD_LORA_RST, BOARD_LORA_BUSY);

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
        SPI.begin(BOARD_LORA_SCK, BOARD_LORA_MISO, BOARD_LORA_MOSI);
        radio = &radioModule;
        break;

    case InitType::PostInitSerial:
        break;
    }
    return true;
}

int16_t boardRadioBegin()
{
    // DIO2 is enabled as RF switch by SX126x::begin().
    ConfigLoRa_t config = boardLoRaConfig();
    radioModule.tcxoVoltage = RADIO_TCXO_VOLTAGE;
    return radioModule.begin(config);
}
