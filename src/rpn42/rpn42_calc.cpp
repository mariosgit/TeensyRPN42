// Free42 on the TeensyRPN42 board: display -> SSD1322 OLED, key matrix -> core, LEDs as key feedback.
#ifdef ENV_RPN42

#include "rpn42.h"

#include <Arduino.h>
#include "rpn42_gfx.h"

#include <Free42lib.h>
#include <common/core_display.h>
#include <common/core_globals.h>
#include <common/core_main.h>
#include <common/shell.h>

int curses_map_key(int key); // main.cpp: terminal key -> HP-42S key code (for remote control)

namespace rpn42 {

// ---------------------------------------------------------------- LCD
// Free42 LCD: 131 x 16 px, 1 bpp, LSB = left. OLED: 256 x 64.
// x: 131 -> 256 (nearest, 125 columns 2 px wide, 6 columns 1 px), y: x3 -> 48 rows at y 16..63.
// The top 14 rows show the annunciators.
static const int LCD_W = 131, LCD_H = 16, LCD_BPL = 17;
static const int LCD_Y0 = 16, LCD_YS = 3;
static uint8_t lcd[LCD_H][LCD_BPL];
static bool lcdDirty = true;

static struct {
    int updn, shf, prt, run, g, rad, bat;
} ann = {};

void calcBlitter(const char *bits, int bpl, int x, int y, int w, int h)
{
    for (int v = y; v < y + h && v < LCD_H; v++)
        for (int u = x; u < x + w && u < LCD_W; u++) {
            uint8_t m = 1u << (u & 7);
            if (bits[v * bpl + (u >> 3)] & m)
                lcd[v][u >> 3] |= m;
            else
                lcd[v][u >> 3] &= ~m;
        }
    lcdDirty = true;
}

void calcAnnunciators(int updn, int shf, int prt, int run, int g, int rad)
{
    if (updn != -1) ann.updn = updn;
    if (shf != -1) ann.shf = shf;
    if (prt != -1) ann.prt = prt;
    if (run != -1) ann.run = run;
    if (g != -1) ann.g = g;
    if (rad != -1) ann.rad = rad;
    lcdDirty = true;
}

static uint8_t shownMinute = 0xFF;

static void render()
{
    Gfx &d = gfx();
    d.clearBuffer();

    // annunciators
    d.setFont(Font::Small);
    if (ann.updn) {
        d.drawTriangle(2, 5, 8, 5, 5, 1);   // up
        d.drawTriangle(11, 1, 17, 1, 14, 5); // down
    }
    if (ann.shf) {
        d.drawBox(26, 0, 33, 11);
        d.setDrawColor(0);
        d.drawStr(28, 9, "SHIFT");
        d.setDrawColor(1);
    }
    if (ann.prt) d.drawStr(70, 9, "PRT");
    if (ann.run) d.drawStr(100, 9, "RUN");
    if (ann.bat) d.drawStr(135, 9, "BAT");
    if (clockAlarmOn()) d.drawStr(160, 9, "ALM");
    if (clockTimerRunning()) { // hourglass
        d.drawTriangle(182, 0, 189, 0, 185, 4);
        d.drawTriangle(182, 9, 189, 9, 185, 5);
    }
    if (ann.g) d.drawStr(196, 9, "GRAD");
    else if (ann.rad) d.drawStr(196, 9, "RAD");
    { // clock (HH:MM), redrawn on the minute
        DateTime t;
        rtcGet(t);
        char buf[8];
        snprintf(buf, sizeof buf, rtcIsSet() ? "%02u:%02u" : "--:--", t.hour, t.min);
        d.drawStr(256 - 6 * 5, 9, buf);
        shownMinute = t.min;
    }

    // LCD pixels; with a menu shown, its row (LCD rows 8..15) in the menu bar grey
    const bool menuRow = get_front_menu() != MENU_NONE;
    for (int v = 0; v < LCD_H; v++) {
        if (v == 8 && menuRow)
            d.setGrey(Gfx::MENU_GREY);
        for (int u = 0; u < LCD_W; u++)
            if (lcd[v][u >> 3] & (1u << (u & 7))) {
                int x0 = u * 256 / LCD_W, x1 = (u + 1) * 256 / LCD_W;
                d.drawBox(x0, LCD_Y0 + v * LCD_YS, x1 - x0, LCD_YS);
            }
    }
    d.setDrawColor(1);
    d.sendBuffer();
}

// ---------------------------------------------------------------- LEDs as key feedback
static const uint16_t LED_STATUS = 12; // D13: status LED (battery level)
static uint8_t heldRow = 0xFF, heldCol = 0xFF;
static bool ledDirty = true;

// Battery level on D13. 0 = no battery (USB only), 1 red, 2 orange, 3 yellow, 4 green
static uint8_t batLevel = 0xFF;
static float batAvg = 0;
static uint32_t tBat = 0;
static const uint8_t BAT_RGB[5][3] = {{0, 0, 12}, {20, 0, 0}, {20, 6, 0}, {14, 12, 0}, {0, 16, 0}};
static const float BAT_STEP[4] = {1.0f, 3.5f, 3.7f, 3.95f}; // lower limit of levels 1..4 (V)

static void batUpdate()
{
    uint32_t now = millis();
    if (batLevel != 0xFF && now - tBat < 2000)
        return;
    tBat = now;
    float v = vbat();
    batAvg = (batLevel == 0xFF) ? v : batAvg * 0.75f + v * 0.25f;
    uint8_t lvl = 0;
    while (lvl < 4 && batAvg >= BAT_STEP[lvl])
        lvl++;
    // hysteresis: move only if 50 mV past the limit
    if (batLevel != 0xFF && lvl != batLevel && batLevel > 0 && lvl > 0) {
        if (lvl > batLevel && batAvg < BAT_STEP[lvl - 1] + 0.05f)
            lvl = batLevel;
        else if (lvl < batLevel && batAvg > BAT_STEP[batLevel - 1] - 0.05f)
            lvl = batLevel;
    }
    if (lvl != batLevel) {
        if (batLevel != 0xFF)
            consoleLog("battery %d mV -> level %u", (int)(batAvg * 1000), lvl);
        batLevel = lvl;
        ledDirty = true;
    }
}

static void updateLeds()
{
    ledFill(5, 3, 1); // dim warm backlight
    if (batLevel <= 4)
        ledSet(LED_STATUS, BAT_RGB[batLevel][0], BAT_RGB[batLevel][1], BAT_RGB[batLevel][2]);
    if (ann.shf)
        ledSet(keyLed(5, 0), 40, 18, 0); // SHIFT active: orange
    if (heldRow != 0xFF) {
        int8_t l = keyLed(heldRow, heldCol);
        if (l >= 0)
            ledSet(l, 40, 40, 40);
    }
    ledShow(); // only called on changes (glitches with constant refresh)
}

// LED identify: light index 0..37 one at a time, index + D number on the OLED and in the log
static void ledIdentify()
{
    Gfx &d = gfx();
    char buf[32];
    for (uint16_t i = 0; i < LED_COUNT; i++) {
        ledFill(0, 0, 0);
        ledSet(i, 40, 40, 40);
        ledShow();
        snprintf(buf, sizeof buf, "LED %u = D%u", i, i + 1);
        printf("%s\r\n", buf);
        d.clearBuffer();
        d.setFont(Font::Big);
        d.drawStr(0, 48, buf);
        d.sendBuffer();
        delay(700);
    }
    lcdDirty = ledDirty = true;
}

// ---------------------------------------------------------------- Free42 key handling
// Same timing as the Free42 desktop shells: timeout1 after 250 ms, timeout2 1750 ms later;
// repeat 1000/500 ms first, then 200/100 ms; timeout3 on request; programs run via keydown(0).
static int curKey = 0;
static bool enqueued = false, keepRunning = false;
static int repeatMode = 0;
static uint32_t tRepeat = 0, tTimeout1 = 0, tTimeout2 = 0, tTimeout3 = 0;
static bool t1Armed = false, t2Armed = false, t3Armed = false;
static bool poweredOff = false;

// Auto off (OLED burn-in, LEDs): after AUTO_OFF_MS without a key, like the HP-42S. Not while a
// program runs or pauses, the service menu is open, an alarm / the timer rings, or with flag 44
// ("continuous on", XEQ "ON"). Timer and alarm keep running while off.
static const uint32_t AUTO_OFF_MS = 10UL * 60 * 1000;
static uint32_t tActivity = 0;

// Time slice for the core: a running program / SOLVE / integration returns from core_keydown()
// after CORE_SLICE_MS (shell_wants_cpu), so the display, keys, timer and alarm get served, and
// the next calcLoop continues it with core_keydown(0).
static const uint32_t CORE_SLICE_MS = 100;
static uint32_t tSlice = 0;

static void cancelTimeout3()
{
    if (t3Armed) {
        t3Armed = false;
        core_timeout3(false);
    }
}

static void keyDown(int key)
{
    if (key != 28) // shift does not cancel timeout3
        cancelTimeout3();
    int rep = 0;
    curKey = key;
    keepRunning = core_keydown(key, &enqueued, &rep);
    repeatMode = rep;
    t1Armed = t2Armed = false;
    uint32_t now = millis();
    if (rep)
        tRepeat = now + (rep == 1 ? 1000 : 500);
    else if (!enqueued) {
        t1Armed = true;
        tTimeout1 = now + 250;
    }
}

static void keyUp()
{
    if (!curKey)
        return;
    curKey = 0;
    repeatMode = 0;
    t1Armed = t2Armed = false;
    if (!enqueued)
        keepRunning = core_keyup();
}

static void keyTimers()
{
    uint32_t now = millis();
    if (curKey && repeatMode && (int32_t)(now - tRepeat) >= 0) {
        int rep = core_repeat();
        repeatMode = rep;
        tRepeat = now + (rep == 1 ? 200 : 100);
    }
    if (curKey && t1Armed && (int32_t)(now - tTimeout1) >= 0) {
        t1Armed = false;
        core_keytimeout1();
        t2Armed = true;
        tTimeout2 = now + 1750;
    }
    if (curKey && t2Armed && (int32_t)(now - tTimeout2) >= 0) {
        t2Armed = false;
        core_keytimeout2();
    }
    if (t3Armed && (int32_t)(now - tTimeout3) >= 0) {
        t3Armed = false;
        if (core_timeout3(true))
            keepRunning = true; // PSE ended: resume the program
    }
}

// ---------------------------------------------------------------- clock while "off"
// The OLED stays on with a dim, dithered clock that drifts a few pixels every minute and flips
// the dither phase, so no pixel is lit all the time (burn-in).
static const uint8_t IDLE_GREY = 6, IDLE_CONTRAST = 50;
static bool idleDirty = false;
static int idleX = 40, idleY = 8, idleDx = 3, idleDy = 2; // top-left of the clock block
static uint8_t idleMinute = 0xFF;

static void drawIdleClock()
{
    static const char *const WD[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    Gfx &d = gfx();
    DateTime t;
    rtcGet(t);
    idleMinute = t.min;
    char hm[8], sub[32];
    snprintf(hm, sizeof hm, rtcIsSet() ? "%02u:%02u" : "--:--", t.hour, t.min);
    snprintf(sub, sizeof sub, "%s %02u.%02u.%s", WD[t.wday], t.day, t.month, clockAlarmOn() ? "  ALM" : "");

    d.setFont(Font::BigDigits);
    const int hw = d.getStrWidth(hm), asc = d.getAscent();
    d.setFont(Font::Small);
    const int sw = d.getStrWidth(sub);
    const int bw = hw > sw ? hw : sw, bh = asc + 12;

    // drift, bouncing at the edges
    idleX += idleDx;
    idleY += idleDy;
    if (idleX < 0 || idleX > Gfx::W - bw) {
        idleDx = -idleDx;
        idleX = idleX < 0 ? 0 : Gfx::W - bw;
    }
    if (idleY < 0 || idleY > Gfx::H - bh) {
        idleDy = -idleDy;
        idleY = idleY < 0 ? 0 : Gfx::H - bh;
    }

    d.clearBuffer();
    d.setGrey(IDLE_GREY);
    d.setFont(Font::BigDigits);
    d.drawStr(idleX + (bw - hw) / 2, idleY + asc, hm);
    d.setFont(Font::Small);
    d.drawStr(idleX + (bw - sw) / 2, idleY + bh, sub);
    d.dither(t.min & 1);
    d.setDrawColor(1);
    d.sendBuffer();
}

static bool savePending = false; // save the state in calcLoop (powerOff can run inside the core)

static void powerOff()
{
    poweredOff = true;
    savePending = true;
    gfx().setContrast(IDLE_CONTRAST); // the OLED stays on: dim clock (drawIdleClock)
    idleDirty = true;
    ledFill(0, 0, 0);
    ledShow();
    boost(false);
    cpuSetMhz(21, false); // slowest clock while off (keys, timer, alarm still served)
    consoleLog("power off (any key wakes up)");
}

static void powerOn()
{
    poweredOff = false;
    tActivity = millis();
    cpuSetMhz(cpuChosenMhz(), false);
    boost(true);
    oledPower(true);
    gfx().setContrast(Gfx::CONTRAST);
    keepRunning = core_powercycle();
    lcdDirty = ledDirty = true;
    consoleLog("power on");
}

// ---------------------------------------------------------------- service / clock menu hooks
// SHIFT EXIT held 1 s: service menu (short press: OFF). SHIFT UP held 1 s: clock menu (short: BST).
// SHIFT DOWN held 1 s: BRICKS game (short: SHIFT DOWN as usual).
static uint8_t holdCode = 0; // 33, 18 or 23 while such a press is pending
static uint32_t tHoldDown = 0;

static void leaveMenu()
{
    heldRow = 0xFF;
    lcdDirty = ledDirty = true; // redraw the calculator
}

// ---------------------------------------------------------------- clock
static void printTime(const char *what)
{
    DateTime t;
    rtcGet(t);
    static const char *const WD[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    printf("%s %04u-%02u-%02u %s %02u:%02u:%02u (RTC %s%s)\r\n", what, t.year, t.month, t.day, WD[t.wday],
           t.hour, t.min, t.sec, rtcSource(), rtcIsSet() ? "" : ", not set");
}

// "YYYYMMDDHHMMSS" (separators allowed: "2026-12-24 14:30:00"); empty: print the time.
static void setTimeDigits(const char *in)
{
    char dig[15];
    uint8_t n = 0;
    for (; *in && n < 14; in++)
        if (*in >= '0' && *in <= '9')
            dig[n++] = *in;
    dig[n] = 0;
    if (n == 0) {
        printTime("time");
        return;
    }
    auto num = [&](int i, int len) { int v = 0; for (int k = 0; k < len; k++) v = v * 10 + dig[i + k] - '0'; return v; };
    DateTime t{};
    if (n == 14) {
        t.year = num(0, 4);
        t.month = num(4, 2);
        t.day = num(6, 2);
        t.hour = num(8, 2);
        t.min = num(10, 2);
        t.sec = num(12, 2);
    }
    if (n != 14 || !rtcSet(t)) {
        printf("time: use time YYYY-MM-DD HH:MM:SS (or YYYYMMDDHHMMSS)\r\n");
        return;
    }
    printTime("time set:");
    lcdDirty = true;
}

// Tool command "TYYYYMMDDHHMMSS" (tools/settime.py): digits follow right after the T.
static void setTimeFromSerial()
{
    char dig[15];
    uint8_t n = 0;
    uint32_t t0 = millis();
    while (n < 14 && millis() - t0 < 300) {
        int c = serialRead();
        if (c < 0)
            continue;
        if (c == '\r' || c == '\n')
            break;
        if (c >= '0' && c <= '9') {
            dig[n++] = c;
            t0 = millis();
        }
    }
    dig[n] = 0;
    setTimeDigits(dig);
}

// ---------------------------------------------------------------- console commands
static bool calcBusy(const char *what)
{
    if (poweredOff || menuActive() || clockActive() || gameActive()) {
        printf("%s: calculator off or in a menu (EXIT first)\r\n", what);
        return true;
    }
    return false;
}

// Program listing pasted into the terminal -> Free42 (core_paste in PRGM mode: a new program
// after the existing ones, as Free42's Paste does). Then the state is saved to flash.
static void importText(const char *text)
{
    if (calcBusy("import"))
        return;
    keyUp();
    const int before = prgms_count;
    const char was = flags.f.prgm_mode;
    flags.f.prgm_mode = 1;
    core_paste(text);
    flags.f.prgm_mode = was;
    redisplay();
    printf("import: %d program(s) added, %d in memory\r\n", prgms_count - before, prgms_count);
    stateSave("import");
    lcdDirty = true;
}

// Program listing(s) as text (like Free42's Copy in PRGM mode).
static void listPrograms(const char *args)
{
    if (calcBusy("list"))
        return;
    keyUp();
    int only = atoi(args); // 1-based, 0 = all
    const int savePrgm = current_prgm;
    const int4 savePc = pc;
    const char was = flags.f.prgm_mode;
    flags.f.prgm_mode = 1;
    for (int i = 0; i < prgms_count; i++) {
        if (only && i != only - 1)
            continue;
        current_prgm = i;
        pc = -1;
        char *txt = core_copy();
        if (!txt)
            break;
        for (char *p = txt; *p; p++) {
            if (*p == '\n')
                putchar('\r');
            putchar(*p);
        }
        printf("\r\n");
        free(txt);
    }
    current_prgm = savePrgm;
    pc = savePc;
    flags.f.prgm_mode = was;
    redisplay();
    lcdDirty = true;
}

static void keypadKey(int c)
{
    if (calcBusy("keys"))
        return;
    int code;
    switch (c) {
    case '\r': case '\n': code = 13; break;      // ENTER
    case 0x7F: case '\b': code = 17; break;       // <-
    case '\t': code = 28; break;                  // SHIFT
    case 0x141: code = 18; break;                 // arrow up
    case 0x142: code = 23; break;                 // arrow down
    default: code = c < 0x100 ? curses_map_key(c) : -1;
    }
    if (code > 0) {
        keyUp();
        keyDown(code);
        keyUp();
        ledDirty = true;
    }
}

static void cmdStatus(const char *)
{
    printTime("clock");
    int vb = (int)(vbat() * 100 + 0.5f), vu = (int)(vbus() * 100 + 0.5f);
    printf("battery %d.%02d V, USB %d.%02d V, CPU %u MHz (chosen %u)\r\n", vb / 100, vb % 100, vu / 100, vu % 100,
           cpuMhz(), cpuChosenMhz());
    int32_t ver;
    uint32_t len;
    if (stateHeader(ver, len))
        printf("saved state: %lu bytes (v%ld)\r\n", (unsigned long)len, (long)ver);
    else
        printf("saved state: none\r\n");
    printf("programs: %d, calculator %s%s%s%s\r\n", prgms_count, poweredOff ? "off" : "on",
           menuActive() ? ", service menu" : "", clockActive() ? ", clock menu" : "", gameActive() ? ", game" : "");
}

static void cmdDfu(const char *)
{
    stateSave("before DFU");
    printf("rebooting into DFU (0483:df11)\r\n");
    Serial.flush();
    delay(100);
    rebootToBootloader();
}

static void cmdMenu(const char *)
{
    if (poweredOff || clockActive() || gameActive()) {
        printf("menu: calculator off or in another menu\r\n");
        return;
    }
    if (menuActive()) {
        KeyEvent ex{6, 0, true}; // EXIT
        menuKey(ex);
        leaveMenu();
    } else
        menuEnter();
}

static void cmdClock(const char *)
{
    if (poweredOff || menuActive() || gameActive()) {
        printf("clock: calculator off or in another menu\r\n");
        return;
    }
    if (clockActive()) {
        KeyEvent ex{6, 0, true};
        clockKey(ex);
        leaveMenu();
    } else
        clockEnter();
}

static void cmdCpu(const char *args)
{
    if (*args) {
        int mhz = atoi(args);
        if (!cpuSetMhz(mhz, true)) {
            printf("cpu: 168, 84, 42 or 21\r\n");
            return;
        }
    }
    printf("CPU %u MHz (SYSCLK %lu Hz)\r\n", cpuMhz(), SystemCoreClock);
}

static void cmdPower(const char *args)
{
    if (!strcmp(args, "off")) {
        if (!poweredOff)
            powerOff();
    } else if (!strcmp(args, "on")) {
        if (poweredOff)
            powerOn();
    }
    printf("calculator %s\r\n", poweredOff ? "off" : "on");
}

static void consoleSetup()
{
    consoleAdd("status", "s", "status | s", "clock, battery, CPU, saved state, programs", cmdStatus);
    consoleAdd("keys", "k", "keys | k", "keypad mode: terminal keys = calculator keys (ESC / Ctrl-C back)", [](const char *) { consoleKeypad(keypadKey); });
    consoleAdd("import", "i", "import | i", "paste a program listing, ends at END (Ctrl-D import, Ctrl-C cancel)",
               [](const char *) { if (!calcBusy("import")) consoleImport(importText); });
    consoleAdd("list", "l", "list | l [n]", "program listing(s) as text, all or number n", listPrograms);
    consoleAdd("time", "t", "time | t [date time]", "show / set the clock: time 2026-12-24 14:30:00", setTimeDigits);
    consoleAdd("save", nullptr, "save", "save the Free42 state to flash now", [](const char *) { stateSave("console"); lcdDirty = true; });
    consoleAdd("menu", "m", "menu | m", "service menu on / off (LED tests)", cmdMenu);
    consoleAdd("clock", nullptr, "clock", "clock menu on / off (timer, alarm)", cmdClock);
    consoleAdd("leds", nullptr, "leds", "LED identify: D1..D38 one by one", [](const char *) { if (!calcBusy("leds")) ledIdentify(); });
    consoleAdd("cpu", nullptr, "cpu [168|84|42|21]", "show / set the CPU clock (kept)", cmdCpu);
    consoleAdd("power", "p", "power | p [on|off]", "calculator on / off", cmdPower);
    consoleAdd("dfu", nullptr, "dfu", "save the state, reboot into the DFU bootloader", cmdDfu);

    consoleAddKey('B', "reboot into DFU (tools/dfu_upload.py)", cmdDfu);
    consoleAddKey('T', "TYYYYMMDDHHMMSS: set the clock (tools/settime.py)", [](const char *) { setTimeFromSerial(); });
    consoleAddKey('P', "all programs as raw hex (tools/rpn42_prog.py get)", [](const char *) { progExport(); });
    consoleAddKey('I', "I<hex>. raw programs in (tools/rpn42_prog.py put)", [](const char *) {
        if (poweredOff || menuActive() || clockActive() || gameActive()) {
            printf("RAW ERROR import: calculator off or in a menu\r\n");
            return;
        }
        keyUp();
        progImport();
        lcdDirty = true;
    });
}

// ---------------------------------------------------------------- setup / loop
void calcSetup()
{
    boardInit();
    delay(300);
    printf("\r\nTeensyRPN42 Free42, SYSCLK %lu Hz\r\n", SystemCoreClock);
    printTime("clock");
    // hold <- while starting: Memory Clear (start without the saved state)
    bool clear = false;
    for (uint32_t t0 = millis(); millis() - t0 < 60;) {
        KeyEvent ev;
        if (pollKey(ev) && ev.down && keyCode(ev.row, ev.col) == 17)
            clear = true;
    }
    stateLoad(clear);
    keepRunning = core_powercycle();
    ledDirty = true;
    consoleSetup();
    consoleBegin();
}

void calcLoop()
{
    static uint32_t tRender = 0, tClock = 0;
    static int lastShift = -1;
    static bool lastAlm = false, lastTmr = false;
    tSlice = millis();

    if (savePending) { // after OFF / auto off, outside any core call
        savePending = false;
        stateSave("off");
    }

    // timer / alarm (also while off): ringing opens the clock menu
    if (clockTick()) {
        if (poweredOff)
            powerOn();
        if (menuActive()) {
            KeyEvent ex{6, 0, true}; // EXIT
            menuKey(ex);
        }
        if (gameActive()) {
            KeyEvent ex{6, 0, true}; // EXIT
            gameKey(ex);
        }
        holdCode = 0;
        keyUp();
        heldRow = 0xFF;
        if (!clockActive())
            clockEnter();
    }

    // keys from the matrix
    KeyEvent ev;
    while (pollKey(ev)) {
        int code = keyCode(ev.row, ev.col);
        consoleLog("%s R%u C%u %s (%d)", ev.down ? "DOWN" : "up  ", ev.row + 1, ev.col, keyName(ev.row, ev.col), code);
        if (!code)
            continue;
        tActivity = millis();
        if (clockActive()) {
            if (!clockKey(ev))
                leaveMenu();
            continue;
        }
        if (gameActive()) {
            if (!gameKey(ev))
                leaveMenu();
            continue;
        }
        if (menuActive()) {
            if (!menuKey(ev))
                leaveMenu();
            continue;
        }
        if (poweredOff) {
            if (ev.down)
                powerOn();
            heldRow = 0xFF; // swallow this press
            continue;
        }
        if (ev.down) {
            keyUp(); // one key at a time
            holdCode = 0;
            heldRow = ev.row;
            heldCol = ev.col;
            if ((code == 33 || code == 18 || code == 23) && ann.shf) { // SHIFT EXIT / UP / DOWN: after 1 s
                holdCode = code;
                tHoldDown = millis();
            } else
                keyDown(code);
        } else if (ev.row == heldRow && ev.col == heldCol) {
            heldRow = 0xFF;
            if (holdCode) { // short press: OFF / BST / SHIFT DOWN as usual
                keyDown(holdCode);
                holdCode = 0;
            }
            keyUp();
        }
        ledDirty = true;
    }
    if (holdCode && millis() - tHoldDown >= 1000) {
        const uint8_t which = holdCode;
        holdCode = 0;
        heldRow = 0xFF;
        keyDown(28); // clear SHIFT in the core
        keyUp();
        if (which == 33)
            menuEnter();
        else if (which == 18)
            clockEnter();
        else
            gameEnter();
    }

    // console (USB / J4): commands, keypad mode, program import; see rpn42_console.cpp
    if (serialAvailable())
        tActivity = millis();
    consolePoll();
    gfx().poll(); // OLED DMA: release the bus once the frame is out

    // auto off
    if (!poweredOff) {
        const uint32_t now = millis();
        if (keepRunning || curKey || t3Armed || holdCode || menuActive() || clockRinging() || shell_always_on(-1))
            tActivity = now;
        else if (now - tActivity >= AUTO_OFF_MS) {
            consoleLog("auto off after %lu min without a key", AUTO_OFF_MS / 60000);
            KeyEvent ex{6, 0, true}; // EXIT closes the clock menu / the game
            if (clockActive()) {
                clockKey(ex);
                leaveMenu();
            }
            if (gameActive()) {
                gameKey(ex);
                leaveMenu();
            }
            powerOff();
        }
    }

    if (menuActive()) {
        menuLoop();
        return;
    }
    if (clockActive()) {
        clockLoop();
        return;
    }
    if (gameActive()) {
        gameLoop();
        return;
    }

    if (!poweredOff) {
        keyTimers();
        if (keepRunning && !curKey) {
            int rep;
            keepRunning = core_keydown(0, &enqueued, &rep); // running a program
        }
    }

    if (ann.shf != lastShift) {
        lastShift = ann.shf;
        ledDirty = true;
    }
    if (!poweredOff)
        batUpdate();
    if (ledDirty && !poweredOff) {
        ledDirty = false;
        updateLeds();
    }
    uint32_t now = millis();
    if (now - tClock >= 1000) {
        tClock = now;
        DateTime t;
        rtcGet(t);
        if (t.min != shownMinute || clockAlarmOn() != lastAlm || clockTimerRunning() != lastTmr)
            lcdDirty = true;
        lastAlm = clockAlarmOn();
        lastTmr = clockTimerRunning();
    }
    if (poweredOff && !savePending) { // after the state save (that takes the CPU a while)
        DateTime t;
        if (!idleDirty) {
            rtcGet(t);
            idleDirty = t.min != idleMinute;
        }
        if (idleDirty) {
            idleDirty = false;
            drawIdleClock();
        }
    }
    if (lcdDirty && !poweredOff && now - tRender >= 20) {
        tRender = now;
        lcdDirty = false;
        render();
    }
}

// Sleep (WFI) until the next interrupt: SysTick every 1 ms, USB, ... Everything here polls with
// millis() at >= 1 ms steps, so only a running program needs the CPU flat out.
static inline void sleepTick() { __WFI(); }

void calcIdle()
{
    if (!keepRunning || poweredOff || menuActive() || clockActive() || gameActive())
        sleepTick();
}

} // namespace rpn42

// ---------------------------------------------------------------- shell callbacks (board specific)
void shell_request_timeout3(int delay)
{
    rpn42::t3Armed = true;
    rpn42::tTimeout3 = millis() + delay;
}

bool shell_wants_cpu()
{
    return rpn42::anyKeyActivity() || rpn42::serialAvailable() || millis() - rpn42::tSlice >= rpn42::CORE_SLICE_MS;
}

void shell_delay(int duration)
{
    uint32_t t0 = millis();
    while (millis() - t0 < (uint32_t)duration) {
        if (rpn42::lcdDirty) { // show progress during PSE / VIEW in programs
            rpn42::lcdDirty = false;
            rpn42::render();
        }
        rpn42::sleepTick();
    }
}

void shell_powerdown()
{
    rpn42::powerOff();
}

bool shell_low_battery()
{
    float vb = rpn42::vbat();
    bool low = vb > 1.0f && vb < 3.4f; // < 1 V: no battery sense (USB only)
    if (low != (bool)rpn42::ann.bat) {
        rpn42::ann.bat = low;
        rpn42::lcdDirty = true;
    }
    return low;
}

void shell_get_time_date(uint4 *time, uint4 *date, int *weekday)
{
    rpn42::DateTime t;
    rpn42::rtcGet(t);
    if (time)
        *time = ((t.hour * 100u + t.min) * 100u + t.sec) * 100u + t.cs; // HHMMSSss
    if (date)
        *date = (t.year * 100u + t.month) * 100u + t.day; // YYYYMMDD
    if (weekday)
        *weekday = t.wday; // 0 = Sunday
}

uint8 shell_get_mem()
{
    extern char _end;
    char *stack_ptr = (char *)__get_MSP();
    return (uint8)(stack_ptr - &_end);
}

int8 shell_random_seed()
{
    return (int8)millis() * 1000 + micros() % 1000;
}

#endif // ENV_RPN42
