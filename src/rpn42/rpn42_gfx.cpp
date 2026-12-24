// OLED drawing: U8g2-style front end on lib/PicoGFX_SSD1322 (Adafruit GFX), see rpn42_gfx.h.
#ifdef ENV_RPN42

#include "rpn42_gfx.h"

#include <Arduino.h>
#include <SPI.h>
#include <string.h>

#include <PicoGFX_SSD1322.h>
#include <Fonts/FreeMonoBold24pt7b.h>
#include <Fonts/FreeMonoBold9pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <Fonts/FreeSansBold24pt7b.h>

namespace rpn42 {

// Adafruit_GrayOLED keeps pins as int8_t: the analog aliases PA4 (0xC4) / PC4 (0xCE) do not fit,
// the plain digital pin index does (and digitalWrite takes both).
static PicoGFX_SSD1322 oled(Gfx::W, Gfx::H, &SPI, (int8_t)pinNametoDigitalPin(PC_4) /* DC */,
                            -1 /* reset: NRST */, (int8_t)pinNametoDigitalPin(PA_4) /* CS */,
                            10500000UL); // STM32duino rounds down: 84 MHz / 8 (10 MHz would give / 16)
static Gfx g;

Gfx &gfx() { return g; }

bool gfxBegin()
{
    SPI.setMOSI(PA7);
    SPI.setMISO(PA6);
    SPI.setSCLK(PA5);
    if (!oled.begin(0, false))
        return false;
    oled.setTextWrap(false);
    g.setTurned(false);
    g.setContrast(Gfx::CONTRAST);
    g.clearBuffer();
    g.sendBuffer();
    return true;
}

// ---------------------------------------------------------------- fonts
static const GFXfont *gfxFontOf(Font f)
{
    switch (f) {
    case Font::Small: return nullptr; // built-in 5x7 in a 6 x 8 cell
    case Font::Mono: return &FreeMonoBold9pt7b;
    case Font::Big: return &FreeSansBold18pt7b;
    case Font::BigDigits: return &FreeSansBold24pt7b;
    case Font::BigMono: return &FreeMonoBold24pt7b;
    }
    return nullptr;
}

static const GFXglyph *glyphOf(const GFXfont *f, char c)
{
    uint8_t u = (uint8_t)c;
    if (u < f->first || u > f->last)
        return nullptr;
    return &f->glyph[u - f->first];
}

void Gfx::setFont(Font f)
{
    font = f;
    oled.setFont(gfxFontOf(f));
}

void Gfx::drawStr(int x, int baseline, const char *s)
{
    oled.setTextColor(color); // no background: transparent like U8g2's _tf fonts
    oled.setTextSize(1);
    // Baseline as in U8g2 / GFX fonts: the glyph ends in the row above it. The built-in font's
    // cursor is its top-left corner, glyph rows 0..6 (row 7 = descenders).
    oled.setCursor(x, gfxFontOf(font) ? baseline : baseline - 7);
    oled.print(s);
}

int Gfx::getStrWidth(const char *s) const
{
    const GFXfont *f = gfxFontOf(font);
    if (!f)
        return 6 * (int)strlen(s);
    int w = 0;
    for (; *s; s++) {
        const GFXglyph *gl = glyphOf(f, *s);
        if (gl)
            w += gl->xAdvance;
    }
    return w;
}

int Gfx::getMaxCharWidth() const
{
    const GFXfont *f = gfxFontOf(font);
    if (!f)
        return 6;
    int w = 0;
    for (uint16_t i = 0; i <= f->last - f->first; i++)
        if (f->glyph[i].xAdvance > w)
            w = f->glyph[i].xAdvance;
    return w;
}

int Gfx::getAscent() const
{
    const GFXfont *f = gfxFontOf(font);
    if (!f)
        return 7;
    const GFXglyph *gl = glyphOf(f, '0');
    return gl ? -gl->yOffset : f->yAdvance * 3 / 4;
}

int Gfx::getDescent() const
{
    const GFXfont *f = gfxFontOf(font);
    if (!f)
        return -1;
    const GFXglyph *gl = glyphOf(f, '0'); // digits, like U8g2's numeric fonts (editor boxes)
    return gl ? -(gl->yOffset + gl->height) : 0;
}

// ---------------------------------------------------------------- shapes
void Gfx::clearBuffer() { oled.fillScreen(BLACK); }
// DMA (SPI1 -> DMA2 Stream 3): starts the transfer and returns; the next frame is drawn into the
// other buffer meanwhile. A full frame (8 KB) takes ~6.3 ms at 10.5 MHz.
void Gfx::sendBuffer()
{
    wait();
    oled.display();
}
void Gfx::wait()
{
    while (!oled.isTransferComplete()) {
    }
}
void Gfx::poll() { oled.isTransferComplete(); }
void Gfx::drawPixel(int x, int y) { oled.drawPixel(x, y, color); }
void Gfx::drawHLine(int x, int y, int w) { oled.drawFastHLine(x, y, w, color); }
void Gfx::drawVLine(int x, int y, int h) { oled.drawFastVLine(x, y, h, color); }
void Gfx::drawBox(int x, int y, int w, int h) { oled.fillRect(x, y, w, h, color); }
void Gfx::drawFrame(int x, int y, int w, int h) { oled.drawRect(x, y, w, h, color); }
void Gfx::drawTriangle(int x0, int y0, int x1, int y1, int x2, int y2) { oled.fillTriangle(x0, y0, x1, y1, x2, y2, color); }

// Works on the panel buffer: the 180 deg rotation keeps the (x + y) parity (W + H - 2 is even).
void Gfx::dither(uint8_t phase)
{
    uint8_t *buf = oled.getBuffer();
    for (int y = 0; y < H; y++) {
        const uint8_t keep = ((y + phase) & 1) ? 0x0F : 0xF0; // even x = high nibble
        uint8_t *line = buf + y * (W / 2);
        for (int b = 0; b < W / 2; b++)
            line[b] &= keep;
    }
}

void Gfx::setContrast(uint8_t level)
{
    wait(); // commands share the bus with a running frame
    oled.setContrast(level);
}

void Gfx::setPowerSave(bool off)
{
    wait();
    if (off)
        oled.displayOff();
    else
        oled.displayOn();
}

// The library's remap (0xA0 0x14 0x11) already matches the mounted module: rotation 0 is the
// board's normal view, 2 the turned one (game).
void Gfx::setTurned(bool turned) { oled.setRotation(turned ? 2 : 0); }

} // namespace rpn42

#endif // ENV_RPN42
