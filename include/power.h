#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include "board-config.h"

// Power supply and battery status.
//
// Boards with a power management chip (T-Beam: AXP192 or AXP2101, HAS_AXP_PMU in board-config.h) report
// the PMU, USB input, battery and power rails. The PMU sits on I2C, so it is read only by
// powerUpdate() (status task, every POWER_UPDATE_S seconds) into a cached snapshot;
// powerStatusJson() serves that snapshot to the web and MQTT tasks without touching I2C.
#ifndef POWER_UPDATE_S
#define POWER_UPDATE_S 10
#endif

// Boards without a PMU can define BATTERY_ADC_PIN (battery voltage through a divider,
// BATTERY_ADC_DIVIDER, BATTERY_CELLS cells in series, BATTERY_OCV_MV percent table) and
// NTC_ADC_PIN (board temperature). Such a board can't tell whether USB is connected.

// Battery plausibility (Li-ion, per cell): above MAX the PMU measures its charger output, not a cell
// (cell disconnected or missing); below DEEP_DISCHARGE the cell is damaged and should not be
// recharged. Reported as power.battery.warning.
#ifndef BATTERY_MAX_PLAUSIBLE_MV
#define BATTERY_MAX_PLAUSIBLE_MV 4350
#endif
#ifndef BATTERY_DEEP_DISCHARGE_MV
#define BATTERY_DEEP_DISCHARGE_MV 3000
#endif

void powerUpdate();
// Writes parent["power"]: the snapshot, or null on boards without power monitoring
void powerStatusJson(JsonObject parent);

#ifdef HAS_AXP_PMU
#include <Arduino.h>
#include <XPowersLib.h>

#if !defined(AXP_SDA) || !defined(AXP_SCL) || !defined(AXP_IRQ)
#error "HAS_AXP_PMU needs AXP_SDA, AXP_SCL and AXP_IRQ in board-config.h"
#endif

extern XPowersLibInterface *PMU;
extern bool axpIrq;

void setup_axp();
void startup_axp();
void axp_gps(uint8_t state);
void axp_lora(bool state);
void axp_display(bool state);
void axp_print();
uint8_t axp_cause();
void axp_sleep();
uint8_t vbatt_bin(uint8_t *txBuffer, uint8_t offset);
#endif
