// Clock menu: clock, countdown timer, alarm (Wecker), set date + time. Outside Free42.
// Open: SHIFT, then hold UP for 1 s (a short press stays BST). EXIT = back to the calculator.
// Top-row keys = screens: CLOCK TIMER ALARM SET.
// Editing (TIMER, ALARM, SET): the marked field takes digits (they shift in from the right; when
// the field is full the next one is marked), + / - = +1 / -1, DOWN = next field, UP or <- = previous.
//   TIMER: R/S start / pause, ENTER = reset to the set time.
//   ALARM: R/S = on / off, ENTER = on. Kept in RTC backup register 2 (survives resets).
//   SET:   ENTER writes date + time to the RTC.
// Key LEDs show the keys that do something on the current screen (like the game).
// No buzzer: a ringing alarm or timer flashes all key LEDs and the OLED. Any key stops it, it stops
// by itself after 60 s. Timer and alarm also run while the menu is closed or the calculator is off.
#ifdef ENV_RPN42

#include "rpn42.h"

#include <Arduino.h>
#include "rpn42_gfx.h"

namespace rpn42 {

enum Screen : uint8_t { S_CLOCK, S_TIMER, S_ALARM, S_SET };
static const char *const LABELS[6] = {"CLOCK", "TIMER", "ALARM", "SET", "", ""};
static const char *const WD[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

static bool active = false;
static Screen screen = S_CLOCK;
static bool dirty = true;
static uint32_t tDraw = 0;
static const char *note = nullptr; // short message on the top line (e.g. "saved")
static uint32_t tNote = 0;

// ---------------------------------------------------------------- field editor
struct Field { uint8_t pos, len; int16_t lo, hi; };
static const Field F_TIMER[3] = {{0, 2, 0, 99}, {3, 2, 0, 59}, {6, 2, 0, 59}};
static const Field F_ALARM[2] = {{0, 2, 0, 23}, {3, 2, 0, 59}};
static const Field F_SET[6] = {{0, 4, 2000, 2099}, {5, 2, 1, 12}, {8, 2, 1, 31},
                               {11, 2, 0, 23},     {14, 2, 0, 59}, {17, 2, 0, 59}};

struct Editor {
    const Field *f;
    uint8_t n;
    const char *tmpl;
    int16_t v[6];
    uint8_t cur, typed;
};
static Editor edTimer{F_TIMER, 3, "00:00:00", {0, 5, 0}, 1, 0};
static Editor edAlarm{F_ALARM, 2, "00:00", {7, 0}, 0, 0};
static Editor edSet{F_SET, 6, "0000-00-00 00:00:00", {2026, 1, 1, 0, 0, 0}, 0, 0};

static uint8_t daysIn(int y, int m)
{
    static const uint8_t D[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) ? 29 : D[(m - 1) % 12];
}

static int16_t hiOf(const Editor &e, uint8_t i)
{
    return (&e == &edSet && i == 2) ? daysIn(e.v[0], e.v[1]) : e.f[i].hi;
}

static void clampField(Editor &e, uint8_t i)
{
    e.v[i] = constrain(e.v[i], e.f[i].lo, hiOf(e, i));
}

static void clampAll(Editor &e)
{
    for (uint8_t i = 0; i < e.n; i++)
        clampField(e, i);
}

static void edDigit(Editor &e, uint8_t dgt)
{
    const Field &f = e.f[e.cur];
    const int mod = f.len == 4 ? 10000 : 100;
    e.v[e.cur] = e.typed ? (e.v[e.cur] * 10 + dgt) % mod : dgt; // first digit starts the field anew
    if (++e.typed >= f.len) {
        clampField(e, e.cur);
        if (&e == &edSet)
            clampField(e, 2); // day after a year / month change
        e.typed = 0;
        if (e.cur + 1 < e.n)
            e.cur++;
    }
}

static void edMove(Editor &e, int dir)
{
    clampAll(e);
    e.typed = 0;
    e.cur = (e.cur + e.n + dir) % e.n;
}

static void edStep(Editor &e, int dir)
{
    clampAll(e);
    e.typed = 0;
    const int lo = e.f[e.cur].lo, hi = hiOf(e, e.cur);
    int v = e.v[e.cur] + dir;
    e.v[e.cur] = v > hi ? lo : v < lo ? hi : v;
    clampAll(e);
}

static void edFormat(const Editor &e, char *buf)
{
    strcpy(buf, e.tmpl);
    for (uint8_t i = 0; i < e.n; i++) {
        char tmp[6];
        snprintf(tmp, sizeof tmp, e.f[i].len == 4 ? "%04d" : "%02d", e.v[i]);
        memcpy(buf + e.f[i].pos, tmp, e.f[i].len);
    }
}

// ---------------------------------------------------------------- timer
static bool tmrRun = false;
static uint32_t tmrEnd = 0;
static int32_t tmrLeftMs = -1; // paused: ms left; -1 = not started (shows the set time)

static int32_t tmrSetMs() { return ((edTimer.v[0] * 60L + edTimer.v[1]) * 60L + edTimer.v[2]) * 1000L; }

static int32_t tmrRemainingMs()
{
    if (tmrRun) {
        int32_t left = (int32_t)(tmrEnd - millis());
        return left > 0 ? left : 0;
    }
    return tmrLeftMs < 0 ? tmrSetMs() : tmrLeftMs;
}

static void tmrStartPause()
{
    if (tmrRun) {
        tmrLeftMs = tmrRemainingMs();
        tmrRun = false;
        consoleLog("timer paused, %ld s left", (long)(tmrLeftMs / 1000));
        return;
    }
    clampAll(edTimer);
    int32_t ms = tmrLeftMs < 0 ? tmrSetMs() : tmrLeftMs;
    if (ms <= 0)
        return;
    tmrEnd = millis() + ms;
    tmrRun = true;
    consoleLog("timer started, %ld s", (long)(ms / 1000));
}

static void tmrReset()
{
    tmrRun = false;
    tmrLeftMs = -1;
}

// ---------------------------------------------------------------- alarm
static const uint32_t ALARM_MAGIC = 0xA1;
static bool almOn = false;
static int32_t almLast = -1; // day * 1440 + minute of the last ring: once per matching minute

static void almLoad()
{
    uint32_t v = bkpRead(2);
    if (v >> 24 != ALARM_MAGIC)
        return;
    almOn = (v >> 16) & 1;
    edAlarm.v[0] = (v >> 8) & 0xFF;
    edAlarm.v[1] = v & 0xFF;
    clampAll(edAlarm);
}

static void almSave()
{
    clampAll(edAlarm);
    bkpWrite(2, ALARM_MAGIC << 24 | (uint32_t)almOn << 16 | (uint32_t)edAlarm.v[0] << 8 | (uint32_t)edAlarm.v[1]);
    consoleLog("alarm %02d:%02d %s", edAlarm.v[0], edAlarm.v[1], almOn ? "on" : "off");
}

// ---------------------------------------------------------------- ringing
enum Ring : uint8_t { R_NONE, R_TIMER, R_ALARM };
static Ring ring = R_NONE;
static uint32_t tRing = 0;
static uint8_t ringPhase = 0xFF;
static const uint32_t RING_MS = 60000;

static void startRing(Ring r)
{
    ring = r;
    tRing = millis();
    ringPhase = 0xFF;
    dirty = true;
    consoleLog("%s ringing", r == R_TIMER ? "timer" : "alarm");
}

static uint8_t ledsShown = 0xFF; // state of the key LEDs (ledsState), 0xFF = refresh

static void stopRing()
{
    if (!ring)
        return;
    ring = R_NONE;
    ledsShown = 0xFF; // menu open: its key LEDs again (clockLoop)
    if (!active) {    // otherwise the calculator backlight (it refreshes its LEDs on return)
        ledFill(5, 3, 1);
        ledShow();
    }
    dirty = true;
    consoleLog("ringing stopped");
}

// ---------------------------------------------------------------- key LEDs (only sent on changes)
// screen keys dim white (current one bright), digits warm, field keys cyan, actions green /
// orange, EXIT red
static const uint8_t DIGIT_CODES[10] = {34, 29, 30, 31, 24, 25, 26, 19, 20, 21};
static const uint8_t EDIT_CODES[5] = {18, 23, 37, 32, 17}; // UP DOWN + - <-

static void ledCode(uint8_t code, uint8_t r, uint8_t g, uint8_t b)
{
    int8_t l = keyLedOfCode(code);
    if (l >= 0)
        ledSet(l, r, g, b);
}

static uint8_t ledsState() // everything the LEDs depend on
{
    const bool fresh = !tmrRun && tmrLeftMs < 0;
    return screen | tmrRun << 2 | fresh << 3 | almOn << 4;
}

static void showKeyLeds()
{
    ledFill(0, 0, 0);
    for (uint8_t k = 1; k <= 4; k++)
        ledCode(k, k - 1 == screen ? 24 : 5, k - 1 == screen ? 24 : 5, k - 1 == screen ? 24 : 5);
    ledCode(33, 12, 0, 0); // EXIT
    const bool editing = (screen == S_TIMER && !tmrRun) || screen == S_ALARM || screen == S_SET;
    if (editing) {
        for (uint8_t c : DIGIT_CODES)
            ledCode(c, 14, 8, 2);
        for (uint8_t c : EDIT_CODES)
            ledCode(c, 0, 18, 30);
    }
    switch (screen) {
    case S_TIMER:
        if (tmrRun) {
            ledCode(36, 20, 12, 0); // R/S pause
            ledCode(13, 20, 12, 0); // ENTER reset
        } else {
            ledCode(36, 0, 25, 0); // R/S start
            if (tmrLeftMs >= 0)
                ledCode(13, 20, 12, 0); // ENTER reset (paused)
        }
        break;
    case S_ALARM:
        ledCode(36, almOn ? 20 : 0, almOn ? 12 : 25, 0); // R/S: off (orange) / on (green)
        if (!almOn)
            ledCode(13, 0, 25, 0); // ENTER on
        break;
    case S_SET:
        ledCode(13, 0, 25, 0); // ENTER save
        break;
    default:
        break;
    }
    ledShow();
}

// ---------------------------------------------------------------- drawing
// Monospace string, centred; the editor's current field inverted.
static void drawFields(const char *s, const Editor *e, int y)
{
    Gfx &d = gfx();
    const int cw = d.getMaxCharWidth(), n = strlen(s), x0 = (256 - n * cw) / 2;
    const int asc = d.getAscent(), desc = d.getDescent();
    for (int i = 0; i < n; i++) {
        bool inv = e && i >= e->f[e->cur].pos && i < e->f[e->cur].pos + e->f[e->cur].len;
        if (inv) {
            d.drawBox(x0 + i * cw, y - asc - 2, cw, asc - desc + 4);
            d.setDrawColor(0);
        }
        char c[2] = {s[i], 0};
        d.drawStr(x0 + i * cw, y, c);
        d.setDrawColor(1);
    }
}

static int bigBaseline() // centre the current font in the area between the top line and the menu bar
{
    return 12 + (38 + gfx().getAscent()) / 2;
}

static void drawCentred(const char *s, int y)
{
    Gfx &d = gfx();
    d.drawStr((256 - d.getStrWidth(s)) / 2, y, s);
}

static void fmtHms(char *buf, size_t n, int32_t ms)
{
    int32_t s = (ms + 999) / 1000; // round up: 00:00:00 only at the end
    snprintf(buf, n, "%02ld:%02ld:%02ld", (long)(s / 3600), (long)(s / 60 % 60), (long)(s % 60));
}

static void drawTop(const char *left, const char *right)
{
    Gfx &d = gfx();
    d.setFont(Font::Small);
    d.drawStr(0, 9, left);
    if (note && millis() - tNote < 1500)
        right = note;
    if (right)
        d.drawStr(256 - d.getStrWidth(right), 9, right);
}

static void drawMenuBar()
{
    Gfx &d = gfx();
    d.setFont(Font::Small);
    for (uint8_t k = 0; k < 6; k++) {
        int x0 = k * 256 / 6 + 1, x1 = (k + 1) * 256 / 6 - 1;
        d.setGrey(Gfx::MENU_GREY);
        d.drawBox(x0, 52, x1 - x0, 12);
        d.setDrawColor(0);
        d.drawStr(x0 + (x1 - x0 - d.getStrWidth(LABELS[k])) / 2, 62, LABELS[k]);
        if (k == screen)
            d.drawBox(x0 + 2, 54, 3, 3);
        d.setDrawColor(1);
    }
}

static void drawRing()
{
    Gfx &d = gfx();
    const bool on = ((millis() - tRing) / 250) % 2 == 0;
    if (on) {
        d.drawBox(0, 0, 256, 64);
        d.setDrawColor(0);
    }
    char buf[24];
    d.setFont(Font::Big);
    if (ring == R_TIMER)
        drawCentred("TIMER", 40);
    else {
        snprintf(buf, sizeof buf, "%02d:%02d", edAlarm.v[0], edAlarm.v[1]);
        drawCentred(buf, 40);
    }
    d.setFont(Font::Small);
    snprintf(buf, sizeof buf, "%s - any key", ring == R_TIMER ? "time is up" : "alarm");
    drawCentred(buf, 58);
    d.setDrawColor(1);
}

static void draw()
{
    Gfx &d = gfx();
    char buf[40], right[40];
    DateTime t;
    rtcGet(t);
    d.clearBuffer();

    if (ring) {
        drawRing();
        d.sendBuffer();
        return;
    }

    switch (screen) {
    case S_CLOCK: {
        snprintf(buf, sizeof buf, "%s %04u-%02u-%02u%s", WD[t.wday], t.year, t.month, t.day, rtcIsSet() ? "" : " (not set)");
        right[0] = 0;
        if (tmrRun) {
            char h[12];
            fmtHms(h, sizeof h, tmrRemainingMs());
            snprintf(right, sizeof right, "TMR %s  ", h);
        }
        if (almOn) {
            size_t n = strlen(right);
            snprintf(right + n, sizeof right - n, "ALM %02d:%02d", edAlarm.v[0], edAlarm.v[1]);
        }
        drawTop(buf, right);
        d.setFont(Font::BigDigits);
        snprintf(buf, sizeof buf, "%02u:%02u:%02u", t.hour, t.min, t.sec);
        drawCentred(buf, bigBaseline());
        break;
    }
    case S_TIMER: {
        const bool fresh = !tmrRun && tmrLeftMs < 0;
        drawTop(tmrRun ? "TIMER running" : fresh ? "TIMER set" : "TIMER paused",
                tmrRun ? "R/S pause" : "R/S start  ENTER reset");
        d.setFont(Font::BigMono);
        if (fresh)
            edFormat(edTimer, buf);
        else
            fmtHms(buf, sizeof buf, tmrRemainingMs());
        drawFields(buf, fresh ? &edTimer : nullptr, bigBaseline());
        break;
    }
    case S_ALARM:
        drawTop(almOn ? "ALARM on" : "ALARM off", "R/S on/off  ENTER on");
        d.setFont(Font::BigMono);
        edFormat(edAlarm, buf);
        drawFields(buf, &edAlarm, bigBaseline());
        break;
    case S_SET:
        snprintf(right, sizeof right, "%s  ENTER save", WD[t.wday]);
        drawTop("SET date + time", right);
        d.setFont(Font::Mono);
        edFormat(edSet, buf);
        drawFields(buf, &edSet, bigBaseline());
        break;
    }
    drawMenuBar();
    d.sendBuffer();
}

static void showNote(const char *s)
{
    note = s;
    tNote = millis();
}

static void setScreen(Screen s)
{
    screen = s;
    if (s == S_SET) { // start from the current time
        DateTime t;
        rtcGet(t);
        edSet.v[0] = t.year;
        edSet.v[1] = t.month;
        edSet.v[2] = t.day;
        edSet.v[3] = t.hour;
        edSet.v[4] = t.min;
        edSet.v[5] = t.sec;
        edSet.cur = 3; // usually the time is wrong, not the date
        edSet.typed = 0;
    }
}

// ---------------------------------------------------------------- API
bool clockActive() { return active; }
bool clockAlarmOn() { return almOn; }
bool clockTimerRunning() { return tmrRun; }
bool clockRinging() { return ring != R_NONE; }

void clockEnter()
{
    active = true;
    ledsShown = 0xFF;
    ringPhase = 0xFF; // ringing: flash from the start
    setScreen(ring == R_TIMER ? S_TIMER : ring == R_ALARM ? S_ALARM : S_CLOCK);
    dirty = true;
    consoleLog("clock menu: CLOCK TIMER ALARM SET on the top row, EXIT back");
}

static int digitOf(uint8_t code)
{
    switch (code) {
    case 34: return 0;
    case 29: return 1;
    case 30: return 2;
    case 31: return 3;
    case 24: return 4;
    case 25: return 5;
    case 26: return 6;
    case 19: return 7;
    case 20: return 8;
    case 21: return 9;
    default: return -1;
    }
}

bool clockKey(const KeyEvent &ev)
{
    const uint8_t code = keyCode(ev.row, ev.col);
    if (!code || !ev.down)
        return active;
    dirty = true;
    if (ring) { // any key only stops the ringing
        stopRing();
        return active;
    }
    if (code >= 1 && code <= 4) {
        setScreen((Screen)(code - 1));
        return active;
    }
    if (code == 33) { // EXIT
        active = false;
        consoleLog("clock menu closed");
        return false;
    }

    Editor *e = nullptr;
    if (screen == S_TIMER && !tmrRun)
        e = &edTimer;
    else if (screen == S_ALARM)
        e = &edAlarm;
    else if (screen == S_SET)
        e = &edSet;

    const int dgt = digitOf(code);
    const bool edit = dgt >= 0 || code == 18 || code == 23 || code == 37 || code == 32 || code == 17;
    if (e && edit) {
        if (e == &edTimer)
            tmrLeftMs = -1; // editing a paused timer starts it over
        if (dgt >= 0) edDigit(*e, dgt);
        else if (code == 37) edStep(*e, +1); // +
        else if (code == 32) edStep(*e, -1); // -
        else if (code == 23) edMove(*e, +1); // DOWN: next field
        else edMove(*e, -1);                 // UP or <-: previous field
        if (e == &edAlarm)
            almSave();
        return active;
    }

    switch (screen) {
    case S_TIMER:
        if (code == 36) tmrStartPause();
        else if (code == 13) tmrReset();
        break;
    case S_ALARM:
        if (code == 36 || code == 13) {
            almOn = code == 13 ? true : !almOn;
            almSave();
            showNote(almOn ? "alarm on" : "alarm off");
        }
        break;
    case S_SET:
        if (code == 13) {
            clampAll(edSet);
            DateTime t{(uint16_t)edSet.v[0], (uint8_t)edSet.v[1], (uint8_t)edSet.v[2],
                       (uint8_t)edSet.v[3], (uint8_t)edSet.v[4], (uint8_t)edSet.v[5], 0, 0};
            bool ok = rtcSet(t);
            almLast = -1;
            showNote(ok ? "saved" : "RTC error");
            consoleLog("clock set %04d-%02d-%02d %02d:%02d:%02d %s", edSet.v[0], edSet.v[1], edSet.v[2],
                   edSet.v[3], edSet.v[4], edSet.v[5], ok ? "ok" : "FAILED");
        }
        break;
    default:
        break;
    }
    return active;
}

bool clockTick()
{
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        almLoad();
    }
    const uint32_t now = millis();
    bool started = false;

    if (tmrRun && (int32_t)(now - tmrEnd) >= 0) {
        tmrReset();
        startRing(R_TIMER);
        started = true;
    }

    static uint32_t tCheck = 0;
    if (now - tCheck >= 200) {
        tCheck = now;
        if (almOn && rtcIsSet()) {
            DateTime t;
            rtcGet(t);
            int32_t stamp = (int32_t)t.day * 1440 + t.hour * 60 + t.min;
            if (t.hour == edAlarm.v[0] && t.min == edAlarm.v[1] && stamp != almLast) {
                almLast = stamp;
                startRing(R_ALARM);
                started = true;
            }
        }
    }

    if (ring && now - tRing >= RING_MS)
        stopRing();
    return started;
}

void clockLoop()
{
    if (!active)
        return;
    const uint32_t now = millis();
    if (ring) {
        uint8_t ph = ((now - tRing) / 250) % 2;
        if (ph != ringPhase) { // LEDs only on the phase change (see README "LED glitches")
            ringPhase = ph;
            if (ph == 0) {
                if (ring == R_ALARM) ledFill(40, 16, 0);
                else ledFill(0, 28, 28);
            } else
                ledFill(0, 0, 0);
            ledShow();
            dirty = true;
        }
    } else if (ledsState() != ledsShown) {
        ledsShown = ledsState();
        showKeyLeds();
    }
    if (dirty || now - tDraw >= 100) {
        tDraw = now;
        dirty = false;
        draw();
    }
}

} // namespace rpn42

#endif // ENV_RPN42
