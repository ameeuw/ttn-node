#ifdef USE_EPAPER
#include "epaper-console.h"
#include <heltec-eink-modules.h>

// Panel class by board revision (see platformio.ini, env heltec-wireless-paper).
#ifndef EPAPER_PANEL
#define EPAPER_PANEL EInkDisplay_WirelessPaperV1_1
#endif

// The constructor initialises the panel's own SPI bus (HSPI) and switches on Vext (GPIO45);
// the radio keeps the default SPI bus.
static EPAPER_PANEL panel;

static constexpr int16_t ROW_PITCH = 15; // px
static constexpr int16_t CHAR_W = 6;     // px, GFX default font at size 1
static constexpr int16_t TOP = 1;        // px

EPaperConsole::EPaperConsole()
{
    lock = xSemaphoreCreateMutex();
    memset(&screen, 0, sizeof(screen));
    memset(screen.text, ' ', sizeof(screen.text));
}

void EPaperConsole::begin()
{
    panel.setRotation(1); // landscape, 250x122
    panel.clear();        // full refresh once
    panel.fastmodeOn();   // partial refreshes from now on
    xTaskCreate(task, "E-Paper", 4096, this, 1, nullptr);
}

void EPaperConsole::putCell(uint8_t col, uint8_t row, char c)
{
    if (row >= ROWS || col >= COLS)
        return;
    if (screen.text[row][col] != c || screen.tile[row][col])
    {
        screen.text[row][col] = c;
        screen.tile[row][col] = false;
        dirty = true;
    }
}

void EPaperConsole::clear()
{
    xSemaphoreTake(lock, portMAX_DELAY);
    for (uint8_t r = 0; r < ROWS; r++)
        for (uint8_t c = 0; c < COLS; c++)
            putCell(c, r, ' ');
    curCol = curRow = 0;
    xSemaphoreGive(lock);
}

void EPaperConsole::clearLine(uint8_t row)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    for (uint8_t c = 0; c < COLS; c++)
        putCell(c, row, ' ');
    xSemaphoreGive(lock);
}

void EPaperConsole::setCursor(uint8_t col, uint8_t row)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    curCol = col;
    curRow = row;
    xSemaphoreGive(lock);
}

size_t EPaperConsole::write(uint8_t c)
{
    if (c == '\r' || c == '\n')
        return 1; // single-line console, like U8x8
    xSemaphoreTake(lock, portMAX_DELAY);
    putCell(curCol, curRow, (char)c);
    if (curCol < COLS)
        curCol++;
    xSemaphoreGive(lock);
    return 1;
}

void EPaperConsole::drawString(uint8_t col, uint8_t row, const char *s)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    for (; *s && col < COLS; s++, col++)
        putCell(col, row, *s);
    xSemaphoreGive(lock);
}

void EPaperConsole::drawGlyph(uint8_t col, uint8_t row, char c)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    putCell(col, row, c);
    xSemaphoreGive(lock);
}

void EPaperConsole::drawTile(uint8_t col, uint8_t row, uint8_t count, uint8_t *tiles)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    for (uint8_t i = 0; i < count && col + i < COLS && row < ROWS; i++)
    {
        uint8_t c = col + i;
        if (!screen.tile[row][c] || memcmp(screen.tileData[row][c], tiles + 8 * i, 8) != 0)
        {
            screen.tile[row][c] = true;
            memcpy(screen.tileData[row][c], tiles + 8 * i, 8);
            dirty = true;
        }
    }
    xSemaphoreGive(lock);
}

void EPaperConsole::render(const Screen &s)
{
    if (++refreshes % EPAPER_FULL_REFRESH_EVERY == 0)
    {
        panel.fastmodeOff();
        panel.clear();
        panel.fastmodeOn();
    }
    panel.clearMemory();
    panel.setTextColor(BLACK);
    panel.setTextSize(1);
    panel.setTextWrap(false);

    char line[COLS + 1];
    for (uint8_t r = 0; r < ROWS; r++)
    {
        int16_t y = TOP + r * ROW_PITCH;
        for (uint8_t c = 0; c < COLS; c++)
            line[c] = s.tile[r][c] ? ' ' : s.text[r][c];
        line[COLS] = '\0';
        panel.setCursor(0, y);
        panel.print(line);

        for (uint8_t c = 0; c < COLS; c++)
        {
            if (!s.tile[r][c])
                continue;
            for (uint8_t x = 0; x < 8; x++)
                for (uint8_t bit = 0; bit < 8; bit++)
                    if (s.tileData[r][c][x] & (1 << bit))
                        panel.drawPixel(c * CHAR_W + x, y + bit, BLACK);
        }
    }
    // Separator under the header row
    panel.drawLine(0, TOP + ROW_PITCH - 4, panel.width() - 1, TOP + ROW_PITCH - 4, BLACK);
    panel.update(); // blocks ~1 s (partial) / ~2-3 s (full)
}

void EPaperConsole::task(void *arg)
{
    EPaperConsole *self = static_cast<EPaperConsole *>(arg);
    static Screen snapshot; // ~3 KB, keep it off the task stack
    uint32_t lastRefresh = 0;
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(250));
        if (!self->dirty || (lastRefresh && millis() - lastRefresh < EPAPER_MIN_REFRESH_MS))
            continue;
        xSemaphoreTake(self->lock, portMAX_DELAY);
        snapshot = self->screen;
        self->dirty = false;
        xSemaphoreGive(self->lock);
        self->render(snapshot);
        lastRefresh = millis();
    }
}

#endif // USE_EPAPER
