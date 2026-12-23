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

// LEDs (SK6805 chain, TIM2 + DMA, blank-first; send only on changes, see README "LED glitches")
static const uint16_t LED_COUNT = 38;
void ledSet(uint16_t i, uint8_t r, uint8_t g, uint8_t b);
void ledFill(uint8_t r, uint8_t g, uint8_t b);
void ledShow();

void boost(bool on);
float vbat(); // V, from BAT_SENSE
float vbus(); // V, from VBUS_DET

void oledPower(bool on);
void oledBegin();
void *oledHandle(); // U8G2* (kept opaque here so the header needs no U8g2 include)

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

// ---- calculator glue (rpn42_calc.cpp)
void calcSetup();
void calcLoop();
void calcBlitter(const char *bits, int bytesperline, int x, int y, int width, int height);
void calcAnnunciators(int updn, int shf, int prt, int run, int g, int rad);

// ---- service menu (rpn42_menu.cpp): LED tests, key + battery test
bool menuActive();
void menuEnter();
bool menuKey(const KeyEvent &ev); // false: menu closed
void menuLoop();

} // namespace rpn42

#endif
