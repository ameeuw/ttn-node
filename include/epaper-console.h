/*******************************************************************************
 *
 *  File:         epaper-console.h
 *
 *  Description:  U8x8-compatible text console on an e-paper panel (heltec-eink-modules).
 *
 *                The firmware's display code speaks the U8x8 API (character grid,
 *                setCursor(col, row), clearLine(), drawTile()). This class keeps that
 *                grid in RAM and redraws the panel from its own low-priority task,
 *                at most every EPAPER_MIN_REFRESH_MS: an e-paper refresh blocks for
 *                ~1-2 s and must never run in the LoRaWAN task (Rx windows) or the
 *                caller's context.
 *
 *                Layout on the 250x122 panel: 8 rows (15 px pitch) of up to 41 chars
 *                (6x8 font), so lines that the 16-column OLEDs cut off are shown in full.
 *
 ******************************************************************************/

#pragma once

#ifndef EPAPER_CONSOLE_H_
#define EPAPER_CONSOLE_H_

#include "board-config.h"

#ifdef USE_EPAPER

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// Minimum time between two panel refreshes (partial refresh ~1 s on the Wireless Paper).
#ifndef EPAPER_MIN_REFRESH_MS
#define EPAPER_MIN_REFRESH_MS 3000
#endif
// Full refresh (black/white flash) after this many partial refreshes, against ghosting.
#ifndef EPAPER_FULL_REFRESH_EVERY
#define EPAPER_FULL_REFRESH_EVERY 50
#endif

class EPaperConsole : public Print
{
public:
    static constexpr uint8_t ROWS = 8;
    static constexpr uint8_t COLS = 41;

    EPaperConsole();

    // U8x8 subset used by utils.cpp / main.cpp
    void begin();
    void clear();
    void clearLine(uint8_t row);
    void setCursor(uint8_t col, uint8_t row);
    void drawString(uint8_t col, uint8_t row, const char *s);
    void drawGlyph(uint8_t col, uint8_t row, char c);
    void drawTile(uint8_t col, uint8_t row, uint8_t count, uint8_t *tiles); // U8x8 tile: 8 column bytes, LSB on top

    size_t write(uint8_t c) override;
    using Print::write;

private:
    struct Screen
    {
        char text[ROWS][COLS];
        bool tile[ROWS][COLS];
        uint8_t tileData[ROWS][COLS][8];
    };

    static void task(void *arg);
    void render(const Screen &s);
    void putCell(uint8_t col, uint8_t row, char c); // caller holds lock

    Screen screen;
    uint8_t curCol = 0, curRow = 0;
    volatile bool dirty = false;
    SemaphoreHandle_t lock;
    uint32_t refreshes = 0;
};

#endif // USE_EPAPER
#endif // EPAPER_CONSOLE_H_
