#include "power.h"
#include "status.h"

#ifdef HAS_AXP_PMU

XPowersLibInterface *PMU = NULL;
bool axpIrq = 0;

void startup_axp()
{
    Wire.begin(AXP_SDA, AXP_SCL);
    if (!PMU)
    {
        PMU = new XPowersAXP2101(Wire);
        if (!PMU->init())
        {
            Serial.println("Warning: Failed to find AXP2101 power management");
            delete PMU;
            PMU = NULL;
        }
        else
        {
            Serial.println("AXP2101 PMU init succeeded");
        }
    }

    if (!PMU)
    {
        PMU = new XPowersAXP192(Wire);
        if (!PMU->init())
        {
            Serial.println("Warning: Failed to find AXP192 power management");
            delete PMU;
            PMU = NULL;
        }
        else
        {
            Serial.println("AXP192 PMU init succeeded");
        }
    }

    // pinMode(AXP_IRQ, INPUT_PULLUP);
    pinMode(AXP_IRQ, INPUT);
    // attachInterrupt(digitalPinToInterrupt(AXP_IRQ), axp_interrupt, FALLING);
}

void setup_axp()
{
    startup_axp();

    if (PMU->getChipModel() == XPOWERS_AXP192)
    {
        // protected esp32 power source
        PMU->setProtectedChannel(XPOWERS_DCDC3);

        // disable not use channel
        PMU->disablePowerOutput(XPOWERS_DCDC2);

        // Set constant current charging current
        PMU->setChargerConstantCurr(XPOWERS_AXP192_CHG_CUR_450MA);

        // Set up the charging voltage
        PMU->setChargeTargetVoltage(XPOWERS_AXP192_CHG_VOL_4V2);
    }
    else if (PMU->getChipModel() == XPOWERS_AXP2101)
    {
        // ESP32 VDD 3300mV
        PMU->setProtectedChannel(XPOWERS_DCDC1);

        // GNSS RTC PowerVDD 3300mV
        PMU->setPowerChannelVoltage(XPOWERS_VBACKUP, 3300);
        PMU->enablePowerOutput(XPOWERS_VBACKUP);

        // Unuse power channel
        PMU->disablePowerOutput(XPOWERS_DCDC2);
        PMU->disablePowerOutput(XPOWERS_DCDC3);
        PMU->disablePowerOutput(XPOWERS_DCDC4);
        PMU->disablePowerOutput(XPOWERS_DCDC5);
        PMU->disablePowerOutput(XPOWERS_ALDO1);
        PMU->disablePowerOutput(XPOWERS_ALDO4);
        PMU->disablePowerOutput(XPOWERS_BLDO1);
        PMU->disablePowerOutput(XPOWERS_BLDO2);
        PMU->disablePowerOutput(XPOWERS_DLDO1);
        PMU->disablePowerOutput(XPOWERS_DLDO2);
    }
    PMU->enableSystemVoltageMeasure();
    PMU->enableVbusVoltageMeasure();
    PMU->enableBattVoltageMeasure();
    if (PMU->getChipModel() == XPOWERS_AXP2101)
        static_cast<XPowersAXP2101 *>(PMU)->enableTemperatureMeasure();
    else if (PMU->getChipModel() == XPOWERS_AXP192)
        static_cast<XPowersAXP192 *>(PMU)->enableTemperatureMeasure();
    // It is necessary to disable the detection function of the TS pin on the board
    // without the battery temperature detection function, otherwise it will cause abnormal charging
    PMU->disableTSPinMeasure();

    // Set the time of pressing the button to turn off
    PMU->setPowerKeyPressOffTime(XPOWERS_POWEROFF_10S);

    uint64_t pmuIrqMask = 0;
    uint64_t pmuIrqDis = 0;

    if (PMU->getChipModel() == XPOWERS_AXP192)
    {
        pmuIrqDis = XPOWERS_AXP192_ALL_IRQ;
        // pmuIrqMask = XPOWERS_AXP192_VBUS_INSERT_IRQ | XPOWERS_AXP192_BAT_INSERT_IRQ | XPOWERS_AXP192_PKEY_SHORT_IRQ;
        pmuIrqMask = XPOWERS_AXP192_PKEY_SHORT_IRQ | XPOWERS_AXP192_PKEY_LONG_IRQ;
    }
    else if (PMU->getChipModel() == XPOWERS_AXP2101)
    {
        pmuIrqDis = XPOWERS_AXP2101_ALL_IRQ;
        // pmuIrqMask |= XPOWERS_AXP2101_BAT_INSERT_IRQ | XPOWERS_AXP2101_BAT_REMOVE_IRQ;      // BATTERY
        // pmuIrqMask |= XPOWERS_AXP2101_VBUS_INSERT_IRQ | XPOWERS_AXP2101_VBUS_REMOVE_IRQ;    // VBUS
        pmuIrqMask |= XPOWERS_AXP2101_PKEY_SHORT_IRQ | XPOWERS_AXP2101_PKEY_LONG_IRQ; // POWER KEY
        // pmuIrqMask |= XPOWERS_AXP2101_BAT_CHG_DONE_IRQ | XPOWERS_AXP2101_BAT_CHG_START_IRQ; // CHARGE
    }
    PMU->disableIRQ(pmuIrqDis);
    PMU->clearIrqStatus();
    PMU->enableIRQ(pmuIrqMask);

    axp_lora(1);
    axp_gps(1);
    axp_display(1);
}

void axp_gps(uint8_t state)
{
    if (state == 0) // disable GPS
    {
        if (PMU->getChipModel() == XPOWERS_AXP192)
        {
            PMU->disablePowerOutput(XPOWERS_LDO3);
        }
        else if (PMU->getChipModel() == XPOWERS_AXP2101)
        {
            PMU->disablePowerOutput(XPOWERS_ALDO3);
        }
        return;
    }

    uint16_t voltage = 3000;
    if (state == 2)
        voltage = 2500;

    if (PMU->getChipModel() == XPOWERS_AXP192)
    {
        PMU->setPowerChannelVoltage(XPOWERS_LDO3, voltage);
        PMU->enablePowerOutput(XPOWERS_LDO3);
    }
    else if (PMU->getChipModel() == XPOWERS_AXP2101)
    {
        PMU->setPowerChannelVoltage(XPOWERS_ALDO3, voltage);
        PMU->enablePowerOutput(XPOWERS_ALDO3);
    }
}

void axp_lora(bool state)
{
    if (state == 0) // disable LoRa
    {
        if (PMU->getChipModel() == XPOWERS_AXP192)
        {
            PMU->disablePowerOutput(XPOWERS_LDO2);
        }
        else if (PMU->getChipModel() == XPOWERS_AXP2101)
        {
            PMU->disablePowerOutput(XPOWERS_ALDO2);
        }
        return;
    }

    if (PMU->getChipModel() == XPOWERS_AXP192)
    {
        PMU->setPowerChannelVoltage(XPOWERS_LDO2, 3300);
        PMU->enablePowerOutput(XPOWERS_LDO2);
    }
    else if (PMU->getChipModel() == XPOWERS_AXP2101)
    {
        PMU->setPowerChannelVoltage(XPOWERS_ALDO2, 3300);
        PMU->enablePowerOutput(XPOWERS_ALDO2);
    }
}

void axp_display(bool state)
{
    if (state == 0) // disable LoRa
    {
        if (PMU->getChipModel() == XPOWERS_AXP192)
        {
            PMU->disablePowerOutput(XPOWERS_DCDC1);
        }
        else if (PMU->getChipModel() == XPOWERS_AXP2101)
        {
            // PMU->disablePowerOutput(XPOWERS_ALDO3);
        }
        return;
    }

    if (PMU->getChipModel() == XPOWERS_AXP192)
    {
        PMU->setPowerChannelVoltage(XPOWERS_DCDC1, 3300);
        PMU->enablePowerOutput(XPOWERS_DCDC1);
    }
    else if (PMU->getChipModel() == XPOWERS_AXP2101)
    {
        // PMU->setPowerChannelVoltage(XPOWERS_ALDO3, 3300);
        // PMU->enablePowerOutput(XPOWERS_ALDO3);
    }
}

void axp_print()
{
    Serial.print("isCharging:");
    Serial.println(PMU->isCharging() ? "YES" : "NO");
    Serial.print("isDischarge:");
    Serial.println(PMU->isDischarge() ? "YES" : "NO");
    Serial.print("isVbusIn:");
    Serial.println(PMU->isVbusIn() ? "YES" : "NO");
    Serial.print("getBattVoltage:");
    Serial.print(PMU->getBattVoltage());
    Serial.println("mV");
    Serial.print("getVbusVoltage:");
    Serial.print(PMU->getVbusVoltage());
    Serial.println("mV");
    Serial.print("getSystemVoltage:");
    Serial.print(PMU->getSystemVoltage());
    Serial.println("mV");
    // The battery percentage may be inaccurate at first use, the PMU will automatically
    // learn the battery curve and will automatically calibrate the battery percentage
    // after a charge and discharge cycle
    if (PMU->isBatteryConnect())
    {
        Serial.print("getBatteryPercent:");
        Serial.print(PMU->getBatteryPercent());
        Serial.println("%");
    }
    Serial.println();

    Serial.printf("=========================================\n");
    if (PMU->isChannelAvailable(XPOWERS_DCDC1))
    {
        Serial.printf("DC1  : %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_DCDC1) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_DCDC1));
    }
    if (PMU->isChannelAvailable(XPOWERS_DCDC2))
    {
        Serial.printf("DC2  : %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_DCDC2) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_DCDC2));
    }
    if (PMU->isChannelAvailable(XPOWERS_DCDC3))
    {
        Serial.printf("DC3  : %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_DCDC3) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_DCDC3));
    }
    if (PMU->isChannelAvailable(XPOWERS_DCDC4))
    {
        Serial.printf("DC4  : %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_DCDC4) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_DCDC4));
    }
    if (PMU->isChannelAvailable(XPOWERS_DCDC5))
    {
        Serial.printf("DC5  : %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_DCDC5) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_DCDC5));
    }
    if (PMU->isChannelAvailable(XPOWERS_LDO2))
    {
        Serial.printf("LDO2 : %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_LDO2) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_LDO2));
    }
    if (PMU->isChannelAvailable(XPOWERS_LDO3))
    {
        Serial.printf("LDO3 : %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_LDO3) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_LDO3));
    }
    if (PMU->isChannelAvailable(XPOWERS_ALDO1))
    {
        Serial.printf("ALDO1: %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_ALDO1) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_ALDO1));
    }
    if (PMU->isChannelAvailable(XPOWERS_ALDO2))
    {
        Serial.printf("ALDO2: %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_ALDO2) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_ALDO2));
    }
    if (PMU->isChannelAvailable(XPOWERS_ALDO3))
    {
        Serial.printf("ALDO3: %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_ALDO3) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_ALDO3));
    }
    if (PMU->isChannelAvailable(XPOWERS_ALDO4))
    {
        Serial.printf("ALDO4: %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_ALDO4) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_ALDO4));
    }
    if (PMU->isChannelAvailable(XPOWERS_BLDO1))
    {
        Serial.printf("BLDO1: %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_BLDO1) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_BLDO1));
    }
    if (PMU->isChannelAvailable(XPOWERS_BLDO2))
    {
        Serial.printf("BLDO2: %s   Voltage: %04u mV \n", PMU->isPowerChannelEnable(XPOWERS_BLDO2) ? "+" : "-", PMU->getPowerChannelVoltage(XPOWERS_BLDO2));
    }
    Serial.printf("=========================================\n");
}

uint8_t axp_cause()
{
    uint8_t ret = 0;
    uint32_t status = PMU->getIrqStatus();
    Serial.print("STATUS => HEX:");
    Serial.print(status, HEX);
    Serial.print(" BIN:");
    Serial.println(status, BIN);

    if (PMU->isPekeyShortPressIrq())
    {
        Serial.println("isPekeyShortPress");
        ret = 1;
    }
    if (PMU->isPekeyLongPressIrq())
    {
        Serial.println("isPekeyLongPress");
        ret = 2;
    }

    PMU->clearIrqStatus();

    return ret;
}

void axp_sleep()
{
    // detachInterrupt(digitalPinToInterrupt(AXP_IRQ));
    esp_sleep_enable_ext0_wakeup((gpio_num_t)AXP_IRQ, 0);
}

uint8_t vbatt_bin(uint8_t *txBuffer, uint8_t offset)
{
    if (PMU->isBatteryConnect())
        txBuffer[offset] = (PMU->getBattVoltage() / 10) - 250;
    else
        txBuffer[offset] = 0xff;
    return offset + 1;
}

// ---------------------------------------------------------------------------
// Status snapshot
// ---------------------------------------------------------------------------
struct PowerRail
{
    const char *name;
    const char *use; // what the T-Beam powers from it, nullptr if unused/unknown
    bool enabled;
    uint16_t voltageMv;
};

struct PowerSnapshot
{
    bool valid = false;
    uint32_t uptimeMs = 0;
    const char *model = nullptr;
    float temperatureC = NAN;
    bool vbusIn = false;
    uint16_t vbusMv = 0;
    uint16_t systemMv = 0;
    bool batteryConnected = false;
    uint16_t batteryMv = 0;
    int batteryPercent = -1;
    bool charging = false;
    bool discharging = false;
    const char *chargeState = nullptr; // AXP2101 only
    const char *batteryWarning = nullptr;
    PowerRail rails[12];
    uint8_t railCount = 0;
};

static PowerSnapshot snapshot;
static SemaphoreHandle_t powerLock = xSemaphoreCreateMutex();

static const char *chargeStateName(xpowers_chg_status_t s)
{
    switch (s)
    {
    case XPOWERS_AXP2101_CHG_TRI_STATE: return "trickle";
    case XPOWERS_AXP2101_CHG_PRE_STATE: return "pre-charge";
    case XPOWERS_AXP2101_CHG_CC_STATE: return "constant-current";
    case XPOWERS_AXP2101_CHG_CV_STATE: return "constant-voltage";
    case XPOWERS_AXP2101_CHG_DONE_STATE: return "done";
    default: return "not-charging";
    }
}

void powerUpdate()
{
    if (!PMU)
        return;
    PowerSnapshot s;
    s.valid = true;
    s.uptimeMs = millis();
    uint8_t model = PMU->getChipModel();
    s.vbusIn = PMU->isVbusIn();
    s.vbusMv = PMU->getVbusVoltage();
    s.systemMv = PMU->getSystemVoltage();
    s.batteryConnected = PMU->isBatteryConnect();
    if (s.batteryConnected)
    {
        s.batteryMv = PMU->getBattVoltage();
        s.batteryPercent = PMU->getBatteryPercent();
        s.charging = PMU->isCharging();
        s.discharging = PMU->isDischarge();
        // A Li-ion cell never sits above ~4.25 V: higher readings are the charger output with
        // the cell disconnected (protection circuit tripped, bad contact) or no cell at all.
        if (s.batteryMv > BATTERY_MAX_PLAUSIBLE_MV)
            s.batteryWarning = "implausible-voltage";
        else if (s.batteryMv < BATTERY_DEEP_DISCHARGE_MV)
            s.batteryWarning = "deeply-discharged";
    }

    // T-Beam usage of the rails (LilyGO schematics v1.1 / v1.2)
    struct RailDef
    {
        uint8_t channel;
        const char *name;
        const char *use;
    };
    static const RailDef axp192Rails[] = {
        {XPOWERS_DCDC1, "DCDC1", "OLED, 3V3 header"},
        {XPOWERS_DCDC2, "DCDC2", nullptr},
        {XPOWERS_DCDC3, "DCDC3", "ESP32"},
        {XPOWERS_LDO2, "LDO2", "LoRa"},
        {XPOWERS_LDO3, "LDO3", "GPS"},
    };
    static const RailDef axp2101Rails[] = {
        {XPOWERS_DCDC1, "DCDC1", "ESP32, OLED"},
        {XPOWERS_DCDC2, "DCDC2", nullptr},
        {XPOWERS_DCDC3, "DCDC3", nullptr},
        {XPOWERS_DCDC4, "DCDC4", nullptr},
        {XPOWERS_DCDC5, "DCDC5", nullptr},
        {XPOWERS_ALDO1, "ALDO1", nullptr},
        {XPOWERS_ALDO2, "ALDO2", "LoRa"},
        {XPOWERS_ALDO3, "ALDO3", "GPS"},
        {XPOWERS_ALDO4, "ALDO4", nullptr},
        {XPOWERS_BLDO1, "BLDO1", nullptr},
        {XPOWERS_BLDO2, "BLDO2", nullptr},
        {XPOWERS_VBACKUP, "VBACKUP", "GPS backup"},
    };
    const RailDef *defs = nullptr;
    size_t n = 0;
    if (model == XPOWERS_AXP2101)
    {
        XPowersAXP2101 *axp = static_cast<XPowersAXP2101 *>(PMU);
        s.model = "AXP2101";
        s.temperatureC = axp->getTemperature();
        if (s.batteryConnected)
            s.chargeState = chargeStateName(axp->getChargerStatus());
        defs = axp2101Rails;
        n = sizeof(axp2101Rails) / sizeof(axp2101Rails[0]);
    }
    else if (model == XPOWERS_AXP192)
    {
        s.model = "AXP192";
        s.temperatureC = static_cast<XPowersAXP192 *>(PMU)->getTemperature();
        defs = axp192Rails;
        n = sizeof(axp192Rails) / sizeof(axp192Rails[0]);
    }
    for (size_t i = 0; i < n && s.railCount < sizeof(s.rails) / sizeof(s.rails[0]); i++)
    {
        if (!PMU->isChannelAvailable(defs[i].channel))
            continue;
        s.rails[s.railCount++] = {defs[i].name, defs[i].use, PMU->isPowerChannelEnable(defs[i].channel),
                                  PMU->getPowerChannelVoltage(defs[i].channel)};
    }

    xSemaphoreTake(powerLock, portMAX_DELAY);
    snapshot = s;
    xSemaphoreGive(powerLock);
}

void powerStatusJson(JsonObject parent)
{
    xSemaphoreTake(powerLock, portMAX_DELAY);
    PowerSnapshot s = snapshot;
    xSemaphoreGive(powerLock);
    if (!s.valid)
    {
        parent["power"] = nullptr;
        return;
    }
    JsonObject p = parent.createNestedObject("power");
    p["source"] = s.vbusIn ? "usb" : (s.batteryConnected ? "battery" : nullptr);

    JsonObject pmu = p.createNestedObject("pmu");
    pmu["model"] = s.model;
    if (isnan(s.temperatureC))
        pmu["temperatureC"] = nullptr;
    else
        pmu["temperatureC"] = serialized(String(s.temperatureC, 1));

    JsonObject usb = p.createNestedObject("usb");
    usb["present"] = s.vbusIn;
    if (s.vbusIn)
        usb["voltageMv"] = s.vbusMv;
    else
        usb["voltageMv"] = nullptr;
    p["systemVoltageMv"] = s.systemMv;

    JsonObject bat = p.createNestedObject("battery");
    bat["present"] = s.batteryConnected;
    if (s.batteryConnected)
    {
        bat["voltageMv"] = s.batteryMv;
        if (s.batteryPercent >= 0 && s.batteryPercent <= 100 && !s.batteryWarning)
            bat["percent"] = s.batteryPercent;
        else
            bat["percent"] = nullptr;
        bat["charging"] = s.charging;
        bat["discharging"] = s.discharging;
        bat["chargeState"] = s.chargeState; // null on AXP192
        bat["warning"] = s.batteryWarning;
    }
    else
    {
        bat["voltageMv"] = nullptr;
        bat["percent"] = nullptr;
        bat["charging"] = false;
        bat["discharging"] = false;
        bat["chargeState"] = nullptr;
        bat["warning"] = nullptr;
    }

    JsonArray rails = p.createNestedArray("rails");
    for (uint8_t i = 0; i < s.railCount; i++)
    {
        JsonObject r = rails.createNestedObject();
        r["name"] = s.rails[i].name;
        r["enabled"] = s.rails[i].enabled;
        r["voltageMv"] = s.rails[i].voltageMv;
        r["use"] = s.rails[i].use;
    }
    p["updatedMs"] = s.uptimeMs;
}

#elif defined(BATTERY_ADC_PIN) // battery voltage through a divider, no PMU

#include <math.h>

#ifndef BATTERY_CELLS
#define BATTERY_CELLS 1
#endif

struct PowerSnapshot
{
    bool valid = false;
    uint32_t uptimeMs = 0;
    uint16_t batteryMv = 0;
    bool batteryConnected = false;
    int batteryPercent = -1;
    const char *batteryWarning = nullptr;
    float boardTemperatureC = NAN;
};

static PowerSnapshot snapshot;
static SemaphoreHandle_t powerLock = xSemaphoreCreateMutex();

static uint32_t readMilliVolts(uint8_t pin)
{
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++)
        sum += analogReadMilliVolts(pin);
    return sum / 16;
}

static int batteryPercent(uint16_t mv)
{
#ifdef BATTERY_OCV_MV
    static const uint16_t ocv[] = BATTERY_OCV_MV; // 100 % ... 0 % in 10 % steps
    const int n = sizeof(ocv) / sizeof(ocv[0]);
    if (mv >= ocv[0])
        return 100;
    for (int i = 1; i < n; i++)
        if (mv >= ocv[i])
        {
            float step = 100.0f / (n - 1);
            float frac = (float)(mv - ocv[i]) / (ocv[i - 1] - ocv[i]);
            return (int)lroundf((n - 1 - i) * step + frac * step);
        }
    return 0;
#else
    return -1;
#endif
}

void powerUpdate()
{
    PowerSnapshot s;
    s.valid = true;
    s.uptimeMs = millis();
    s.batteryMv = (uint16_t)(readMilliVolts(BATTERY_ADC_PIN) * BATTERY_ADC_DIVIDER);
    // Without a battery the divider input floats near 0 V.
    s.batteryConnected = s.batteryMv >= BATTERY_CELLS * 2500;
    if (s.batteryConnected)
    {
        if (s.batteryMv > BATTERY_CELLS * BATTERY_MAX_PLAUSIBLE_MV)
            s.batteryWarning = "implausible-voltage";
        else if (s.batteryMv < BATTERY_CELLS * BATTERY_DEEP_DISCHARGE_MV)
            s.batteryWarning = "deeply-discharged";
        s.batteryPercent = batteryPercent(s.batteryMv);
    }
#ifdef NTC_ADC_PIN
    // 10k NTC (B 3950) to GND, 10k series resistor to 3.3 V
    float v = readMilliVolts(NTC_ADC_PIN) / 1000.0f;
    if (v > 0.05f && v < 3.25f)
    {
        float r = 10000.0f * v / (3.3f - v);
        s.boardTemperatureC = 1.0f / (logf(r / 10000.0f) / 3950.0f + 1.0f / 298.15f) - 273.15f;
    }
#endif
    xSemaphoreTake(powerLock, portMAX_DELAY);
    snapshot = s;
    xSemaphoreGive(powerLock);
}

void powerStatusJson(JsonObject parent)
{
    xSemaphoreTake(powerLock, portMAX_DELAY);
    PowerSnapshot s = snapshot;
    xSemaphoreGive(powerLock);
    if (!s.valid)
    {
        parent["power"] = nullptr;
        return;
    }
    // Same shape as with a PMU; what the board can't measure is null.
    JsonObject p = parent.createNestedObject("power");
    p["source"] = s.batteryConnected ? "battery" : "usb";
    p["pmu"] = nullptr;
    if (isnan(s.boardTemperatureC))
        p["boardTemperatureC"] = nullptr;
    else
        p["boardTemperatureC"] = serialized(String(s.boardTemperatureC, 1));
    JsonObject usb = p.createNestedObject("usb");
    usb["present"] = nullptr;
    usb["voltageMv"] = nullptr;
    p["systemVoltageMv"] = nullptr;

    JsonObject bat = p.createNestedObject("battery");
    bat["present"] = s.batteryConnected;
    bat["cells"] = BATTERY_CELLS;
    bat["voltageMv"] = s.batteryConnected ? s.batteryMv : (uint16_t)0;
    if (!s.batteryConnected)
        bat["voltageMv"] = nullptr;
    if (s.batteryConnected && s.batteryPercent >= 0 && !s.batteryWarning)
        bat["percent"] = s.batteryPercent;
    else
        bat["percent"] = nullptr;
    bat["charging"] = false; // no charger on such boards
    bat["discharging"] = s.batteryConnected;
    bat["chargeState"] = nullptr;
    bat["warning"] = s.batteryWarning;
    p.createNestedArray("rails");
    p["updatedMs"] = s.uptimeMs;
}

#else // no power monitoring on this board

void powerUpdate() {}
void powerStatusJson(JsonObject parent) { parent["power"] = nullptr; }

#endif // HAS_AXP_PMU / BATTERY_ADC_PIN
