// Service menu: LED tests + key/battery test, outside Free42.
// Open: SHIFT, then hold EXIT for 1 s (short press stays OFF), or 'M' in the terminal.
// Top-row keys = menu keys (like the HP-42S), UP/DOWN = page, +/- = brightness, EXIT = back.
// These keys are lit on top of the LED pattern (like the game), except in WALK, BLINK and ROW,
// where the pattern itself is the test.
#ifdef ENV_RPN42

#include "rpn42.h"

#include <Arduino.h>
#include "rpn42_gfx.h"
#include <math.h>

namespace rpn42 {

enum Mode : uint8_t { M_OFF, M_SOLID, M_RAINBOW, M_RAINBOW_FIX, M_BREATHE, M_SCANNER, M_TWINKLE, M_WALK, M_BLINK, M_ROW };
static const char *const MODE_NAMES[] = {"off", "solid", "rainbow", "rainbow fix", "breathe",
                                         "scanner", "twinkle", "walk", "blink", "row"};
struct Rgb { uint8_t r, g, b; const char *name; };
static const Rgb COLORS[] = {{255, 120, 20, "warm"}, {255, 255, 255, "white"}, {255, 0, 0, "red"},
                             {0, 255, 0, "green"},   {0, 0, 255, "blue"},      {0, 255, 255, "cyan"},
                             {255, 0, 255, "magenta"}, {255, 200, 0, "yellow"}};
static const uint8_t NCOLORS = sizeof COLORS / sizeof COLORS[0];
static const uint8_t LEVELS[] = {1, 2, 4, 8, 16, 32, 64, 96, 128, 192, 255};
static const uint8_t NLEVELS = sizeof LEVELS;
static const uint8_t SPEEDS[] = {1, 2, 4, 8, 16};
static const uint8_t NSPEEDS = sizeof SPEEDS;
static const uint16_t LED_MAX_MA = 200; // rough current limiter
static const uint8_t ROW_FIRST[8] = {0, 6, 12, 18, 23, 28, 33, 38}; // first LED index per key row

// ---- menu pages: 6 labels each (top-row keys)
enum Act : uint8_t { A_NONE, A_SOLID, A_RAINBOW, A_BREATHE, A_SCANNER, A_TWINKLE, A_WALK,
                     A_COLOR, A_BRI_DN, A_BRI_UP, A_SPD_DN, A_SPD_UP, A_OFF,
                     A_BLINK, A_ROW, A_RAINBOW_FIX, A_CPU, A_CLR };
struct Item { const char *label; Act act; };
static const Item PAGES[][6] = {
    {{"SOLID", A_SOLID}, {"RAINB", A_RAINBOW}, {"BREAT", A_BREATHE}, {"SCAN", A_SCANNER}, {"TWINK", A_TWINKLE}, {"WALK", A_WALK}},
    {{"COLOR", A_COLOR}, {"BRI-", A_BRI_DN}, {"BRI+", A_BRI_UP}, {"SPD-", A_SPD_DN}, {"SPD+", A_SPD_UP}, {"OFF", A_OFF}},
    {{"BLINK", A_BLINK}, {"ROW", A_ROW}, {"RBFIX", A_RAINBOW_FIX}, {"", A_NONE}, {"CLR", A_CLR}, {"CPU", A_CPU}},
};
static const uint8_t NPAGES = sizeof PAGES / sizeof PAGES[0];

static bool active = false;
static uint8_t page = 0;
static bool clrArmed = false; // CLR pressed once: the next CLR erases the memory
static Mode mode = M_SOLID;
static uint8_t colorIdx = 0, levelIdx = 1, speedIdx = 1, rowIdx = 0;
static uint8_t px[LED_COUNT][3];
static bool ledDirty = true, oledDirty = true;
static uint32_t tFrame = 0, tOled = 0;
static uint8_t heldRow = 0xFF, heldCol = 0xFF;
static char lastKey[40] = "-";
static uint16_t estMa = 0;
static bool limited = false;

static bool animated() { return mode == M_RAINBOW || mode == M_BREATHE || mode == M_SCANNER || mode == M_TWINKLE || mode == M_WALK; }
static inline uint8_t scale8(uint8_t c, uint8_t l) { return (uint16_t)c * l / 255; }

static void setPx(uint16_t i, uint8_t r, uint8_t g, uint8_t b) { px[i][0] = r; px[i][1] = g; px[i][2] = b; }
static void fillPx(uint8_t r, uint8_t g, uint8_t b) { for (uint16_t i = 0; i < LED_COUNT; i++) setPx(i, r, g, b); }

// hue 0..1535, full saturation, value v
static void setHue(uint16_t i, uint16_t h, uint8_t v)
{
    h %= 1536;
    uint8_t f = h & 255, r, g, b;
    switch (h >> 8) {
    case 0: r = 255; g = f; b = 0; break;
    case 1: r = 255 - f; g = 255; b = 0; break;
    case 2: r = 0; g = 255; b = f; break;
    case 3: r = 0; g = 255 - f; b = 255; break;
    case 4: r = f; g = 0; b = 255; break;
    default: r = 255; g = 0; b = 255 - f; break;
    }
    setPx(i, scale8(r, v), scale8(g, v), scale8(b, v));
}

static void renderFrame(uint32_t now)
{
    const uint8_t lvl = LEVELS[levelIdx], spd = SPEEDS[speedIdx];
    const Rgb &c = COLORS[colorIdx];
    const uint8_t cr = scale8(c.r, lvl), cg = scale8(c.g, lvl), cb = scale8(c.b, lvl);

    switch (mode) {
    case M_OFF: fillPx(0, 0, 0); break;
    case M_SOLID: fillPx(cr, cg, cb); break;
    case M_RAINBOW:
    case M_RAINBOW_FIX: {
        uint16_t base = mode == M_RAINBOW ? (uint16_t)(now * spd / 4) : 0;
        for (uint16_t i = 0; i < LED_COUNT; i++)
            setHue(i, base + i * 1536 / LED_COUNT, lvl);
        break;
    }
    case M_BREATHE: { // 2 s period at x1
        float s = 0.5f - 0.5f * cosf((now * spd % 2000) * (2 * (float)M_PI / 2000));
        uint8_t l = (uint8_t)(lvl * s);
        fillPx(scale8(c.r, l), scale8(c.g, l), scale8(c.b, l));
        break;
    }
    case M_SCANNER: {
        uint32_t t = (now * spd / 60) % (2 * (LED_COUNT - 1));
        int pos = t < LED_COUNT ? (int)t : (int)(2 * (LED_COUNT - 1) - t);
        for (int i = 0; i < LED_COUNT; i++) {
            int d = abs(i - pos);
            uint8_t l = d == 0 ? lvl : d == 1 ? lvl / 4 : d == 2 ? lvl / 16 : 0;
            setPx(i, scale8(c.r, l), scale8(c.g, l), scale8(c.b, l));
        }
        break;
    }
    case M_TWINKLE:
        for (uint16_t i = 0; i < LED_COUNT; i++)
            setPx(i, px[i][0] * 7 / 8, px[i][1] * 7 / 8, px[i][2] * 7 / 8);
        if ((long)random(100) < 10 * spd)
            setPx(random(LED_COUNT), cr, cg, cb);
        break;
    case M_WALK: { // one LED along the chain, D number on the OLED; 0.8 s per LED at x1
        static uint16_t lastI = 0xFFFF;
        uint16_t i = (now * spd / 800) % LED_COUNT;
        fillPx(0, 0, 0);
        setPx(i, cr ? cr : 1, cg, cb);
        if (i != lastI) {
            lastI = i;
            snprintf(lastKey, sizeof lastKey, "walk: LED %u = D%u", i, i + 1);
            oledDirty = true;
        }
        break;
    }
    case M_BLINK: // 1 s lit / 1 s black, frames sent only on the phase change
        if ((now / 1000) & 1) fillPx(0, 0, 0);
        else fillPx(cr, cg, cb);
        break;
    case M_ROW: // one key row lit (supply drop test: compare a row alone vs all lit)
        fillPx(0, 0, 0);
        for (uint16_t i = ROW_FIRST[rowIdx]; i < ROW_FIRST[rowIdx + 1]; i++)
            setPx(i, cr, cg, cb);
        break;
    }
}

static bool itemOn(Act a) // the small square: the active mode
{
    return (a == A_SOLID && mode == M_SOLID) || (a == A_RAINBOW && mode == M_RAINBOW) ||
           (a == A_BREATHE && mode == M_BREATHE) || (a == A_SCANNER && mode == M_SCANNER) ||
           (a == A_TWINKLE && mode == M_TWINKLE) || (a == A_WALK && mode == M_WALK) ||
           (a == A_OFF && mode == M_OFF) || (a == A_BLINK && mode == M_BLINK) ||
           (a == A_ROW && mode == M_ROW) || (a == A_RAINBOW_FIX && mode == M_RAINBOW_FIX);
}

// menu keys dim white (active mode bright, CLR orange / red when armed), UP/DOWN cyan,
// +/- yellow, EXIT red
static void keyHints(uint8_t out[][3])
{
    if (mode == M_WALK || mode == M_BLINK || mode == M_ROW)
        return;
    auto put = [&](uint8_t code, uint8_t r, uint8_t g, uint8_t b) {
        int8_t l = keyLedOfCode(code);
        if (l >= 0) {
            out[l][0] = r;
            out[l][1] = g;
            out[l][2] = b;
        }
    };
    for (uint8_t k = 0; k < 6; k++) {
        const Act a = PAGES[page][k].act;
        if (a == A_NONE)
            put(k + 1, 0, 0, 0);
        else if (a == A_CLR)
            put(k + 1, clrArmed ? 40 : 20, clrArmed ? 0 : 6, 0);
        else if (itemOn(a))
            put(k + 1, 24, 24, 24);
        else
            put(k + 1, 5, 5, 5);
    }
    put(18, 0, 18, 30); // UP
    put(23, 0, 18, 30); // DOWN
    put(37, 16, 12, 0); // +
    put(32, 16, 12, 0); // -
    put(33, 12, 0, 0);  // EXIT
}

static void showLeds()
{
    // held key: white (key test), then a rough current limit (~12 mA per channel at 255, 1 mA idle)
    uint8_t out[LED_COUNT][3];
    memcpy(out, px, sizeof out);
    keyHints(out);
    if (heldRow != 0xFF) {
        int8_t l = keyLed(heldRow, heldCol);
        if (l >= 0)
            out[l][0] = out[l][1] = out[l][2] = 40;
    }
    uint32_t sum = 0;
    for (uint16_t i = 0; i < LED_COUNT; i++)
        sum += out[i][0] + out[i][1] + out[i][2];
    uint32_t ma = sum * 12 / 255 + LED_COUNT;
    bool lim = ma > LED_MAX_MA;
    if (lim) {
        uint32_t k = (LED_MAX_MA - LED_COUNT) * 256 / (ma - LED_COUNT);
        for (uint16_t i = 0; i < LED_COUNT; i++)
            for (uint8_t j = 0; j < 3; j++)
                out[i][j] = out[i][j] * k / 256;
    }
    if (lim != limited || (uint16_t)ma / 10 != estMa / 10)
        oledDirty = true;
    limited = lim;
    estMa = ma;
    for (uint16_t i = 0; i < LED_COUNT; i++)
        ledSet(i, out[i][0], out[i][1], out[i][2]);
    ledShow(); // blank-first
}

static void drawOled()
{
    Gfx &d = gfx();
    char buf[64];
    d.clearBuffer();
    d.setFont(Font::Small);

    DateTime t;
    rtcGet(t);
    snprintf(buf, sizeof buf, "SERVICE %u/%u  %04u-%02u-%02u %02u:%02u:%02u %s%s", page + 1, NPAGES, t.year,
             t.month, t.day, t.hour, t.min, t.sec, rtcSource(), rtcIsSet() ? "" : "?");
    d.drawStr(0, 9, buf);

    const bool colored = mode != M_OFF && mode != M_RAINBOW && mode != M_RAINBOW_FIX;
    snprintf(buf, sizeof buf, "LED %s%s%s L%u x%u ~%umA%s", MODE_NAMES[mode], colored ? " " : "",
             colored ? COLORS[colorIdx].name : "", LEVELS[levelIdx], SPEEDS[speedIdx], estMa, limited ? " LIM" : "");
    if (mode == M_ROW) {
        size_t n = strlen(buf);
        snprintf(buf + n, sizeof buf - n, " R%u", rowIdx + 1);
    }
    d.drawStr(0, 21, buf);

    int vb = (int)(vbat() * 100 + 0.5f), vu = (int)(vbus() * 100 + 0.5f);
    snprintf(buf, sizeof buf, "BAT %d.%02dV  USB %d.%02dV  CPU %uMHz", vb / 100, vb % 100, vu / 100, vu % 100, cpuMhz());
    d.drawStr(0, 33, buf);

    snprintf(buf, sizeof buf, "KEY %s", lastKey);
    d.drawStr(0, 45, buf);

    // menu bar like the HP-42S: inverted boxes, a small square marks the active mode
    for (uint8_t k = 0; k < 6; k++) {
        const Item &it = PAGES[page][k];
        int x0 = k * 256 / 6 + 1, x1 = (k + 1) * 256 / 6 - 1;
        d.setGrey(Gfx::MENU_GREY);
        d.drawBox(x0, 52, x1 - x0, 12);
        d.setDrawColor(0);
        const char *label = it.act == A_CLR && clrArmed ? "SURE?" : it.label;
        int w = d.getStrWidth(label);
        d.drawStr(x0 + (x1 - x0 - w) / 2, 62, label);
        if (itemOn(it.act))
            d.drawBox(x0 + 2, 54, 3, 3);
        d.setDrawColor(1);
    }
    d.sendBuffer();
}

static void setMode(Mode m)
{
    if (m == M_ROW && mode == M_ROW)
        rowIdx = (rowIdx + 1) % 7; // ROW again: next row
    mode = m;
    if (m == M_TWINKLE)
        fillPx(0, 0, 0);
    consoleLog("service: LED %s", MODE_NAMES[m]);
}

static void doAct(Act a)
{
    switch (a) {
    case A_NONE: return;
    case A_SOLID: setMode(M_SOLID); break;
    case A_RAINBOW: setMode(M_RAINBOW); break;
    case A_BREATHE: setMode(M_BREATHE); break;
    case A_SCANNER: setMode(M_SCANNER); break;
    case A_TWINKLE: setMode(M_TWINKLE); break;
    case A_WALK: setMode(M_WALK); break;
    case A_OFF: setMode(M_OFF); break;
    case A_BLINK: setMode(M_BLINK); break;
    case A_ROW: setMode(M_ROW); break;
    case A_RAINBOW_FIX: setMode(M_RAINBOW_FIX); break;
    case A_COLOR: colorIdx = (colorIdx + 1) % NCOLORS; consoleLog("service: colour %s", COLORS[colorIdx].name); break;
    case A_BRI_DN: if (levelIdx > 0) levelIdx--; consoleLog("service: level %u", LEVELS[levelIdx]); break;
    case A_BRI_UP: if (levelIdx < NLEVELS - 1) levelIdx++; consoleLog("service: level %u", LEVELS[levelIdx]); break;
    case A_SPD_DN: if (speedIdx > 0) speedIdx--; consoleLog("service: speed x%u", SPEEDS[speedIdx]); break;
    case A_SPD_UP: if (speedIdx < NSPEEDS - 1) speedIdx++; consoleLog("service: speed x%u", SPEEDS[speedIdx]); break;
    case A_CPU: { // 168 -> 84 -> 42 -> 21 -> 168 MHz
        uint16_t c = cpuChosenMhz(), next = c == 168 ? 84 : c == 84 ? 42 : c == 42 ? 21 : 168;
        bool ok = cpuSetMhz(next, true);
        consoleLog("service: CPU %u MHz%s (SYSCLK %lu Hz)", cpuMhz(), ok ? "" : " - change failed", SystemCoreClock);
        break;
    }
    case A_CLR: // Memory Clear: press twice
        if (clrArmed)
            stateClear(); // does not return (reset)
        clrArmed = true;
        consoleLog("service: CLR again = Memory Clear (erase programs, variables, stack; restart)");
        ledDirty = oledDirty = true;
        return;
    }
    clrArmed = false;
    ledDirty = oledDirty = true;
}

// ---------------------------------------------------------------- API
bool menuActive() { return active; }

void menuEnter()
{
    active = true;
    clrArmed = false;
    heldRow = 0xFF;
    strcpy(lastKey, "-");
    if (mode == M_TWINKLE)
        fillPx(0, 0, 0);
    ledDirty = oledDirty = true;
    consoleLog("service menu: top row = menu keys, UP/DOWN page, +/- brightness, EXIT back");
}

static void menuLeave()
{
    active = false;
    consoleLog("service menu closed");
}

// Returns false when the menu was closed.
bool menuKey(const KeyEvent &ev)
{
    const uint8_t code = keyCode(ev.row, ev.col);
    if (!code)
        return active;
    if (!ev.down) {
        if (ev.row == heldRow && ev.col == heldCol) {
            heldRow = 0xFF;
            ledDirty = true;
        }
        return active;
    }
    heldRow = ev.row;
    heldCol = ev.col;
    snprintf(lastKey, sizeof lastKey, "R%u C%u %s (%u)", ev.row + 1, ev.col, keyName(ev.row, ev.col), code);
    ledDirty = oledDirty = true;

    if (code < 1 || code > 6)
        clrArmed = false; // any other key cancels CLR
    if (code >= 1 && code <= 6)
        doAct(PAGES[page][code - 1].act);
    else if (code == 18) // UP
        page = (page + NPAGES - 1) % NPAGES;
    else if (code == 23) // DOWN
        page = (page + 1) % NPAGES;
    else if (code == 37) // +
        doAct(A_BRI_UP);
    else if (code == 32) // -
        doAct(A_BRI_DN);
    else if (code == 33) // EXIT
        menuLeave();
    return active;
}

void menuLoop()
{
    if (!active)
        return;
    uint32_t now = millis();

    static uint8_t blinkPhase = 2;
    if (mode == M_BLINK) {
        uint8_t ph = (now / 1000) & 1;
        if (ph != blinkPhase) {
            blinkPhase = ph;
            ledDirty = true;
        }
    }
    // animated modes: a frame every 30 ms; static modes: only on changes (see README "LED glitches")
    if ((animated() && now - tFrame >= 30) || ledDirty) {
        tFrame = now;
        ledDirty = false;
        renderFrame(now);
        showLeds();
    }
    if (oledDirty || now - tOled >= 250) { // voltages, clock
        tOled = now;
        oledDirty = false;
        drawOled();
    }
}

} // namespace rpn42

#endif // ENV_RPN42
