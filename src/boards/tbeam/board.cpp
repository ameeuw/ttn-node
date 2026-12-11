#include "radiolib-node.h"

// SX1276; the LoRaWAN stack also needs DIO1 (RxTimeout), see SX127xDio1Irq.
SX127xDio1Irq<SX1276> radioModule = new Module(BOARD_LORA_NSS, BOARD_LORA_DIO0, BOARD_LORA_RST, BOARD_LORA_DIO1);

#ifdef USE_DISPLAY
// SSD1306 OLED (no reset) on the PMU's I2C bus.
U8X8_SSD1306_128X64_NONAME_HW_I2C displayImpl(/*rst*/ U8X8_PIN_NONE, /*scl*/ AXP_SCL, /*sda*/ AXP_SDA);
Display_t &display = displayImpl;
#endif

bool boardInit(InitType initType)
{
    switch (initType)
    {
    case InitType::Hardware:
        // The radio supply is switched on by setup_axp() earlier in setup().
        SPI.begin(); // variant defaults: SCK 5, MISO 19, MOSI 27, SS 18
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
