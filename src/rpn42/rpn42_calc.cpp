// Free42 on the TeensyRPN42 board: display -> SSD1322 OLED, key matrix -> core, LEDs as key feedback.
#ifdef ENV_RPN42

#include "rpn42.h"

#include <Arduino.h>
#include <U8g2lib.h>

#include <Free42lib.h>
#include <common/core_main.h>
#include <common/shell.h>

int curses_map_key(int key); // main.cpp: terminal key -> HP-42S key code (for remote control)

namespace rpn42 {

static U8G2 &oled() { return *static_cast<U8G2 *>(oledHandle()); }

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
    U8G2 &d = oled();
    d.clearBuffer();

    // annunciators
    d.setFont(u8g2_font_6x10_tf);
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

    // LCD pixels
    for (int v = 0; v < LCD_H; v++)
        for (int u = 0; u < LCD_W; u++)
            if (lcd[v][u >> 3] & (1u << (u & 7))) {
                int x0 = u * 256 / LCD_W, x1 = (u + 1) * 256 / LCD_W;
                d.drawBox(x0, LCD_Y0 + v * LCD_YS, x1 - x0, LCD_YS);
            }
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
            printf("battery %d mV -> level %u\n", (int)(batAvg * 1000), lvl);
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
    U8G2 &d = oled();
    char buf[32];
    for (uint16_t i = 0; i < LED_COUNT; i++) {
        ledFill(0, 0, 0);
        ledSet(i, 40, 40, 40);
        ledShow();
        snprintf(buf, sizeof buf, "LED %u = D%u", i, i + 1);
        printf("%s\r\n", buf);
        d.clearBuffer();
        d.setFont(u8g2_font_logisoso32_tf);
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

static bool savePending = false; // save the state in calcLoop (powerOff can run inside the core)

static void powerOff()
{
    poweredOff = true;
    savePending = true;
    oledPower(false);
    ledFill(0, 0, 0);
    ledShow();
    boost(false);
    cpuSetMhz(21, false); // slowest clock while off (keys, timer, alarm still served)
    printf("power off (any key wakes up)\r\n");
}

static void powerOn()
{
    poweredOff = false;
    tActivity = millis();
    cpuSetMhz(cpuChosenMhz(), false);
    boost(true);
    oledPower(true);
    keepRunning = core_powercycle();
    lcdDirty = ledDirty = true;
    printf("power on\r\n");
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

// Terminal: "T" alone prints the time, "TYYYYMMDDHHMMSS" (separators allowed) sets it.
// tools/settime.py sends the computer's local time.
static void setTimeFromSerial()
{
    char dig[15];
    uint8_t n = 0;
    uint32_t t0 = millis();
    while (n < 14 && millis() - t0 < 300) {
        if (!Serial.available())
            continue;
        int c = Serial.read();
        if (c == '\r' || c == '\n')
            break;
        if (c >= '0' && c <= '9') {
            dig[n++] = c;
            t0 = millis();
        }
    }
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
        printf("time: use TYYYYMMDDHHMMSS, e.g. T20261223143000\r\n");
        return;
    }
    printTime("time set:");
    lcdDirty = true;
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
        printf("%s R%u C%u %s (%d)\r\n", ev.down ? "DOWN" : "up  ", ev.row + 1, ev.col, keyName(ev.row, ev.col), code);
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

    // keys from the terminal (USB / J4): press + release; 'B' = reboot into DFU, 'L' = LED identify
    while (Serial.available()) {
        int ch = Serial.read();
        tActivity = millis();
        if (ch == 'B') { // works everywhere (also in the service menu): tools/dfu_upload.py
            stateSave("before DFU");
            printf("rebooting into DFU (0483:df11)\r\n");
            Serial.flush();
            delay(100);
            rebootToBootloader();
        }
        if (ch == 'M' && !poweredOff && !clockActive() && !gameActive()) {
            if (menuActive()) {
                KeyEvent ex{6, 0, true}; // EXIT
                menuKey(ex);
                leaveMenu();
            } else
                menuEnter();
            continue;
        }
        if (ch == 'T') {
            setTimeFromSerial();
            continue;
        }
        if (ch == 'S') { // save the Free42 state to flash now
            stateSave("terminal");
            lcdDirty = true;
            continue;
        }
        if (ch == 'P') { // export all programs (tools/rpn42_prog.py get)
            progExport();
            continue;
        }
        if (ch == 'I') { // import programs: I<hex>. (tools/rpn42_prog.py put)
            if (poweredOff || menuActive() || clockActive() || gameActive()) {
                printf("RAW ERROR import: calculator off or in a menu\r\n");
                continue;
            }
            keyUp();
            progImport();
            lcdDirty = true;
            continue;
        }
        if (menuActive() || clockActive() || gameActive())
            continue;
        if (ch == 'L') {
            ledIdentify();
            continue;
        }
        int code = curses_map_key(ch);
        if (code > 0 && !poweredOff) {
            keyUp();
            keyDown(code);
            keyUp();
        }
    }

    // auto off
    if (!poweredOff) {
        const uint32_t now = millis();
        if (keepRunning || curKey || t3Armed || holdCode || menuActive() || clockRinging() || shell_always_on(-1))
            tActivity = now;
        else if (now - tActivity >= AUTO_OFF_MS) {
            printf("auto off after %lu min without a key\r\n", AUTO_OFF_MS / 60000);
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
    return rpn42::anyKeyActivity() || Serial.available() || millis() - rpn42::tSlice >= rpn42::CORE_SLICE_MS;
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
