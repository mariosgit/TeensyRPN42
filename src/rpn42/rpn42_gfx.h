// OLED drawing for the TeensyRPN42: SSD1322 256 x 64, 16 grey levels (lib/PicoGFX_SSD1322 +
// Adafruit GFX). A small U8g2-style front end so the screens read the same as before:
// text at a baseline, colour 0 / 1 plus grey levels, explicit clearBuffer() / sendBuffer().
#pragma once

#ifdef ENV_RPN42

#include <stdint.h>

namespace rpn42 {

enum class Font : uint8_t {
    Small,     // 6 px wide (Adafruit built-in 5x7), status lines, menu bars
    Mono,      // FreeMonoBold9pt: 11 px monospace (date + time editor)
    Big,       // FreeSansBold18pt: big text ("TIMER", LED identify)
    BigDigits, // FreeSansBold24pt: the clock
    BigMono,   // FreeMonoBold24pt: 28 px monospace digits (timer / alarm editor)
};

class Gfx {
public:
    static const int W = 256, H = 64;
    static const uint8_t BLACK = 0, WHITE = 15;
    static const uint8_t MENU_GREY = 10;  // HP-style menu bars (white would be too harsh)
    static const uint8_t CONTRAST = 160;  // normal contrast (SSD1322 0xC1)

    void clearBuffer();
    void sendBuffer(); // starts the DMA transfer and returns (waits for the previous one first)
    void wait();       // until the last frame is out (before touching SPI / CPU clock)
    void poll();       // finish a transfer in the background (call from the main loop)

    // 0 = black, 1 = white (as with U8g2); setGrey() for the levels in between
    void setDrawColor(uint8_t c) { color = c ? WHITE : BLACK; }
    void setGrey(uint8_t level) { color = level > 15 ? 15 : level; }
    uint8_t drawColor() const { return color; }

    void setFont(Font f);
    void drawStr(int x, int baseline, const char *s);
    int getStrWidth(const char *s) const;
    int getMaxCharWidth() const; // widest glyph (= the advance of a monospace font)
    int getAscent() const;       // height of '0' above the baseline
    int getDescent() const;      // of '0' below the baseline, <= 0 (U8g2 style)

    void drawPixel(int x, int y);
    void drawHLine(int x, int y, int w);
    void drawVLine(int x, int y, int h);
    void drawBox(int x, int y, int w, int h);   // filled
    void drawFrame(int x, int y, int w, int h); // outline
    void drawTriangle(int x0, int y0, int x1, int y1, int x2, int y2); // filled

    // Checkerboard dither: clears every other pixel; phase 0 / 1 picks which half stays lit.
    void dither(uint8_t phase);

    void setContrast(uint8_t level);
    void setPowerSave(bool off);
    void setTurned(bool turned); // false: the board's normal orientation (module mounted rotated)

private:
    uint8_t color = WHITE;
    Font font = Font::Small;
};

bool gfxBegin(); // SPI1 pins, display init
Gfx &gfx();

} // namespace rpn42

#endif // ENV_RPN42
