#include "radiolib-node.h"

#ifdef USE_DISPLAY
// Optional external SSD1306 OLED (no reset) using hardware I2C.
U8X8_SSD1306_128X64_NONAME_HW_I2C displayImpl(/*rst*/ U8X8_PIN_NONE, /*scl*/ SCL, /*sda*/ SDA);
Display_t &display = displayImpl;
#endif

bool boardInit(InitType initType)
{
    return true; // no radio: `radio` stays nullptr, LoRaWAN is disabled
}

int16_t boardRadioBegin()
{
    return RADIOLIB_ERR_UNSUPPORTED;
}
