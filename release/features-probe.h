// Feature probe: which capabilities does the firmware of one board have?
//
// release/pio_release.py preprocesses this file with the flags of the environment (the -D
// flags of platformio.ini and the macros of the board's board-config.h) and reads the
// `ttn_feature <id> [<value>]` lines that survive. Only what the firmware really uses is
// listed here; the labels of the ids are in release/features.py.
//
// Not listed on purpose:
//   BOARD_SD_CS   the pin is only held high; SD card support needs USE_SD
//   BOARD_FAN     the pin is only switched off, there is no fan control
//   BOARD_LED_PIN only used with USE_LED
#include "board-config.h"

ttn_feature_probe_begin
#ifdef NO_RADIO
ttn_feature no_radio
#endif
#if defined(TX_PA_GAIN_DB) && !defined(NO_RADIO)
ttn_feature external_pa TX_PA_GAIN_DB
#endif
#ifdef HAS_GPS
ttn_feature gps
#endif
#if defined(HAS_AXP_PMU)
ttn_feature pmu
ttn_feature battery_pmu
#elif defined(BATTERY_ADC_PIN)
#ifndef BATTERY_CELLS
#define BATTERY_CELLS 1
#endif
ttn_feature battery_adc BATTERY_CELLS
#ifdef NTC_ADC_PIN
ttn_feature temperature
#endif
#endif
#if defined(USE_DISPLAY) && defined(USE_EPAPER)
ttn_feature epaper
#elif defined(USE_DISPLAY)
ttn_feature display
#endif
#ifdef USE_RTC
ttn_feature rtc
#endif
#ifdef USE_SD
ttn_feature sd
#endif
#if defined(USE_LED) && defined(BOARD_LED_PIN)
ttn_feature led
#endif
#ifdef BOARD_HAS_PSRAM
ttn_feature psram
#endif
ttn_feature_probe_end
