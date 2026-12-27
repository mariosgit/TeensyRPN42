// TeensyRPN42 board (STM32F405RGT6): hardware layer + Free42 glue.
// Only compiled with -DENV_RPN42 (pio env "rpn42"); see test/bringup for the bring-up test.
#pragma once

#ifdef ENV_RPN42

#include <stdint.h>

namespace rpn42 {

// ---- board (rpn42_board.cpp)
void boardInit(); // pins, USB/J4 serial, boost on, OLED, LED driver

// Keys: 7 x 6 matrix, debounced. Returns true and fills the event when a key changed.
struct KeyEvent {
    uint8_t row, col; // 0-based
    bool down;
};
bool pollKey(KeyEvent &ev);   // scans at most every 5 ms
bool anyKeyActivity();        // quick scan for shell_wants_cpu(): any key state change pending?
uint8_t keyCode(uint8_t row, uint8_t col); // HP-42S key code 1..37, 0 = no switch
int8_t keyLed(uint8_t row, uint8_t col);   // LED chain index, -1 = none
const char *keyName(uint8_t row, uint8_t col);
int8_t keyLedOfCode(uint8_t code);         // LED of HP-42S key code 1..37, -1 = none

// LEDs (SK6805 chain, TIM2 + DMA, blank-first; send only on changes, see README "LED glitches")
static const uint16_t LED_COUNT = 38;
void ledSet(uint16_t i, uint8_t r, uint8_t g, uint8_t b);
void ledFill(uint8_t r, uint8_t g, uint8_t b);
void ledShow();

// CPU clock 168, 84, 42 or 21 MHz (AHB prescaler; USB, J4 UART, LED timing and OLED SPI unaffected).
// keep: the user's choice, kept in RTC backup register 3 and applied at start-up;
// otherwise temporary (21 MHz while the calculator is off).
bool cpuSetMhz(uint16_t mhz, bool keep);
uint16_t cpuMhz();
uint16_t cpuChosenMhz();

void boost(bool on);
float vbat(); // V, from BAT_SENSE
float vbus(); // V, from VBUS_DET

void oledPower(bool on);
void oledBegin(); // drawing: rpn42_gfx.h

[[noreturn]] void rebootToBootloader();

// RTC on the 32.768 kHz crystal (LSI fallback). Runs as long as 3V3 is up (VBAT = 3V3).
struct DateTime {
    uint16_t year;
    uint8_t month, day, hour, min, sec;
    uint8_t cs;   // 1/100 s (read only)
    uint8_t wday; // 0 = Sunday (read only)
};
void rtcGet(DateTime &t);
bool rtcSet(const DateTime &t); // weekday is computed
bool rtcIsSet();                // false until the time was set once (since power-up)
const char *rtcSource();        // "LSE", "LSI"
// RTC backup registers (kept like the RTC while 3V3 is up). 0 = DFU marker, 1 = "time set",
// 2 = alarm (clock menu), 3 = CPU clock, 4 = "state loading" marker, 5 = game best score;
// bkpWrite refuses 0 and 1.
uint32_t bkpRead(uint8_t i);
void bkpWrite(uint8_t i, uint32_t v);

// ---- Free42 state in flash (rpn42_state.cpp)
void stateLoad(bool skip);        // instead of core_init(); skip = Memory Clear
void stateSave(const char *why);  // core_save_state() into flash (skipped when unchanged)
bool stateHeader(int32_t &version, uint32_t &len);
void stateClear();  // erase the saved state + reset (service menu CLR)
void progExport();  // terminal 'P': all programs as hex (tools/rpn42_prog.py)
bool progImport();  // terminal 'I<hex>.': add programs, then save the state

int serialRead();      // next byte from USB CDC or J4, -1 = none
bool serialAvailable();

// ---- console (rpn42_console.cpp): command line on USB + J4
typedef void (*ConsoleFn)(const char *args);
typedef void (*KeypadFn)(int c); // byte, or 0x100 + final byte of an escape sequence ('A' up, 'B' down)
typedef void (*ImportFn)(const char *text);
void consoleBegin();
void consolePoll();
void consoleAdd(const char *name, const char *alias, const char *usage, const char *help, ConsoleFn fn);
void consoleAddKey(char key, const char *help, ConsoleFn fn); // uppercase immediate key (tools)
void consoleHelp();
void consoleLog(const char *fmt, ...) __attribute__((format(printf, 1, 2))); // event log (ESC toggles)
void consoleKeypad(KeypadFn fn); // terminal keys -> fn until ESC / Ctrl-C
void consoleImport(ImportFn fn); // collect pasted text until END / Ctrl-D, then fn(text)

// ---- calculator glue (rpn42_calc.cpp)
void calcSetup();
void calcLoop();
void calcIdle(); // after calcLoop: sleep until the next interrupt unless a program is running
void calcBlitter(const char *bits, int bytesperline, int x, int y, int width, int height);
void calcAnnunciators(int updn, int shf, int prt, int run, int g, int rad);

// ---- service menu (rpn42_menu.cpp): LED tests, key + battery test
bool menuActive();
void menuEnter();
bool menuKey(const KeyEvent &ev); // false: menu closed
void menuLoop();

// ---- clock menu (rpn42_clock.cpp): clock, countdown timer, alarm, set date + time
bool clockActive();
void clockEnter();
bool clockKey(const KeyEvent &ev); // false: menu closed
void clockLoop();                  // while the menu is open: display, ringing LEDs
bool clockTick();                  // always (also when "off"): true when an alarm / the timer starts ringing
bool clockAlarmOn();
bool clockTimerRunning();
bool clockRinging();

// ---- BRICKS game (rpn42_game.cpp): SHIFT + hold DOWN
bool gameActive();
void gameEnter();
bool gameKey(const KeyEvent &ev); // false: game closed
void gameLoop();

} // namespace rpn42

#endif
