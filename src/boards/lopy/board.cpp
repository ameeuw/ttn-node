#include "radiolib-node.h"

// DIO0/1/2 share GPIO23 (via diodes), so DIO1 is the same pin as DIO0.
#ifdef RADIO_SX1276 // LoPy4
SX127xDio1Irq<SX1276> radioModule = new Module(BOARD_LORA_NSS, BOARD_LORA_DIO, RADIOLIB_NC, BOARD_LORA_DIO);
#else
SX127xDio1Irq<SX1272> radioModule = new Module(BOARD_LORA_NSS, BOARD_LORA_DIO, RADIOLIB_NC, BOARD_LORA_DIO);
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
        SPI.begin(BOARD_LORA_SCK, BOARD_LORA_MISO, BOARD_LORA_MOSI, BOARD_LORA_NSS);
        radio = &radioModule;
        break;

    case InitType::PostInitSerial:
        break;
    }
    return true;
}

int16_t boardRadioBegin()
{
    ConfigLoRa_t config = boardLoRaConfig();
    return radioModule.begin(config);
}
