#ifdef BOARD_TBEAM_1W
#include "radiolib-node.h"

// SX1262 behind the T-Beam 1W's external PA. LoRaWANNode sets the output power as an
// EIRP target (max 16 dBm in EU868); RadioLib subtracts the PA gain (setOutputPowerOffset
// in boardRadioBegin) so the antenna port gets that target instead of target + ~10 dB.
// SX1262::setOutputPower() resets the PA ramp to 200 us on every call: restore 800 us.
class SX1262ExternalPA : public SX1262
{
public:
    explicit SX1262ExternalPA(Module *mod) : SX1262(mod) {}

    int16_t setOutputPower(int8_t power) override
    {
        int16_t state = SX1262::setOutputPower(power);
        if (state != RADIOLIB_ERR_NONE)
            return state;
        return setPaRampTime(RADIOLIB_SX126X_PA_RAMP_800U);
    }
};

SX1262ExternalPA radioModule(new Module(TBEAM1W_RADIO_CS, TBEAM1W_RADIO_DIO1, TBEAM1W_RADIO_RST, TBEAM1W_RADIO_BUSY));
Node lorawanNode(&radioModule, &EU868);

#ifdef USE_SERIAL
SerialPort_t &serial = Serial;
#endif

#ifdef USE_LED
#error "Invalid option: USE_LED is not supported on this board."
#endif

#ifdef USE_DISPLAY
// SH1106 OLED on I2C SDA 8 / SCL 9.
U8X8_SH1106_128X64_NONAME_HW_I2C displayImpl(/*rst*/ U8X8_PIN_NONE, /*scl*/ TBEAM1W_I2C_SCL, /*sda*/ TBEAM1W_I2C_SDA);
Display_t &display = displayImpl;
#endif

bool boardInit(InitType initType)
{
    switch (initType)
    {
    case InitType::Hardware:
        // Power the radio, PA and LNA before anything talks to the SX1262.
        pinMode(TBEAM1W_RADIO_LDO_EN, OUTPUT);
        digitalWrite(TBEAM1W_RADIO_LDO_EN, HIGH);
        pinMode(TBEAM1W_RADIO_CTRL, OUTPUT);
        digitalWrite(TBEAM1W_RADIO_CTRL, LOW); // LNA off until RadioLib enters RX

        // The SD card shares the SPI bus: keep it deselected.
        pinMode(TBEAM1W_SD_CS, OUTPUT);
        digitalWrite(TBEAM1W_SD_CS, HIGH);

        // GPS on, fan off (the PA runs far below 1 W at LoRaWAN power levels).
        pinMode(TBEAM1W_GPS_EN, OUTPUT);
        digitalWrite(TBEAM1W_GPS_EN, HIGH);
        pinMode(TBEAM1W_FAN, OUTPUT);
        digitalWrite(TBEAM1W_FAN, LOW);

        Wire.begin(TBEAM1W_I2C_SDA, TBEAM1W_I2C_SCL);
        SPI.begin(TBEAM1W_SPI_SCK, TBEAM1W_SPI_MISO, TBEAM1W_SPI_MOSI);
        delay(10); // let the radio LDO settle

        radio = &radioModule;
        node = &lorawanNode;
        break;

    case InitType::PostInitSerial:
    {
        // I2C bus scan (LilyGO documents only the SH1106 at 0x3C; no PMU on this board).
        Serial.print(F("I2C devices:"));
        for (uint8_t addr = 0x08; addr < 0x78; addr++)
        {
            Wire.beginTransmission(addr);
            if (Wire.endTransmission() == 0)
                Serial.printf(" 0x%02X", addr);
        }
        Serial.println();
        break;
    }
    }
    return true;
}

int16_t boardRadioBegin()
{
    // LNA control: HIGH only while receiving.
    static const uint32_t rfSwitchPins[Module::RFSWITCH_MAX_PINS] = {
        TBEAM1W_RADIO_CTRL, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC};
    static const Module::RfSwitchMode_t rfSwitchTable[] = {
        {Module::MODE_IDLE, {LOW}},
        {Module::MODE_RX, {HIGH}},
        {Module::MODE_TX, {LOW}},
        END_OF_MODE_TABLE,
    };
    radioModule.setRfSwitchTable(rfSwitchPins, rfSwitchTable);

    // Set before begin(): begin() already applies an output power.
    int16_t state = radioModule.setOutputPowerOffset(TX_PA_GAIN_DB);
    if (state != RADIOLIB_ERR_NONE)
        return state;
    // DIO2 is enabled as RF switch by SX126x::begin().
    ConfigLoRa_t config; // LoRaWANNode reconfigures frequency, SF, sync word and power itself
    config.frequency = RADIOLIB_UNIT_KILO(868100);
    radioModule.tcxoVoltage = TBEAM1W_TCXO_VOLTAGE;
    return radioModule.begin(config);
}

#endif // BOARD_TBEAM_1W
