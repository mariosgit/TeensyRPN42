// TeensyRPN42 hardware layer. Taken from test/bringup/bringup.cpp (tested on the board).
#ifdef ENV_RPN42

#include "rpn42.h"

#include <Arduino.h>
#include <SPI.h>
#include <U8g2lib.h>

namespace rpn42 {

// ---------------------------------------------------------------- pins
static const uint32_t PIN_BOOST_EN = PC3;  // high = 5 V boost on
static const uint32_t PIN_LED_DATA = PB10; // TIM2_CH3 -> 74AHCT1G125 -> D1
static const uint32_t PIN_BAT_SENSE = PA0; // Vbat / 2
static const uint32_t PIN_VBUS_DET = PA1;  // Vbus * 150k / 250k
static const uint32_t PIN_OLED_CS = PA4;
static const uint32_t PIN_OLED_DC = PC4; // OLED reset is tied to NRST

static const uint8_t NROWS = 7, NCOLS = 6;
static const uint32_t ROW_PINS[NROWS] = {PA9, PA10, PD2, PC12, PC11, PC10, PA15};
static const uint32_t COL_PINS[NCOLS] = {PC7, PC8, PC9, PB5, PB6, PB7};

// HP-42S key codes (GETKEY numbering), [row][col]; 0 = no switch at that matrix position.
// Row 3: ENTER is 2u on COL0 (no COL1). Rows 4..7 have no COL3 switch.
static const uint8_t KEYCODE[NROWS][NCOLS] = {
    {1, 2, 3, 4, 5, 6},       // SIG+ 1/x SQRT LOG LN XEQ
    {7, 8, 9, 10, 11, 12},    // STO RCL RDN SIN COS TAN
    {13, 0, 14, 15, 16, 17},  // ENTER x<>y +/- E <-
    {18, 19, 20, 0, 21, 22},  // UP 7 8 9 /
    {23, 24, 25, 0, 26, 27},  // DOWN 4 5 6 *
    {28, 29, 30, 0, 31, 32},  // SHIFT 1 2 3 -
    {33, 34, 35, 0, 36, 37},  // EXIT 0 . R/S +
};
static const char *const KEYNAMES[38] = {
    "?",    "SIG+", "1/x", "SQRT", "LOG", "LN", "XEQ", "STO",   "RCL", "RDN",
    "SIN",  "COS",  "TAN", "ENTER", "x<>y", "+/-", "E", "<-",   "UP",  "7",
    "8",    "9",    "/",   "DOWN", "4",   "5",  "6",  "*",      "SHIFT", "1",
    "2",    "3",    "-",   "EXIT", "0",   ".",  "R/S", "+"};
// LED chain index = D number - 1. ENTER: D14 (13). D13 (12) is the battery status LED (calc code).
static const int8_t KEY_LED[NROWS][NCOLS] = {
    {0, 1, 2, 3, 4, 5},      {6, 7, 8, 9, 10, 11},    {13, -1, 14, 15, 16, 17}, {18, 19, 20, -1, 21, 22},
    {23, 24, 25, -1, 26, 27}, {28, 29, 30, -1, 31, 32}, {33, 34, 35, -1, 36, 37},
};

uint8_t keyCode(uint8_t r, uint8_t c) { return (r < NROWS && c < NCOLS) ? KEYCODE[r][c] : 0; }
int8_t keyLed(uint8_t r, uint8_t c) { return (r < NROWS && c < NCOLS) ? KEY_LED[r][c] : -1; }
const char *keyName(uint8_t r, uint8_t c) { return KEYNAMES[keyCode(r, c)]; }

// ---------------------------------------------------------------- objects
static U8G2_SSD1322_NHD_256X64_F_4W_HW_SPI oled(U8G2_R2, // module mounted rotated 180 deg
                                                PIN_OLED_CS, PIN_OLED_DC, U8X8_PIN_NONE);
static HardwareSerial uart2(PA3, PA2); // J4

void *oledHandle() { return &oled; }
void oledPower(bool on) { oled.setPowerSave(on ? 0 : 1); }

// ---------------------------------------------------------------- ROM bootloader (DFU) by command
// rebootToBootloader() leaves a marker in an RTC backup register and resets. The next start
// sees it in SystemClock_Config() (before any clock change), clears it and jumps into the
// ST ROM bootloader (USB DFU 0483:df11). tools/dfu_upload.py uses this ('B' on the console).
static const uint32_t BOOTLOADER_MAGIC = 0x44465521; // "DFU!"
static const uint32_t SYSTEM_MEMORY = 0x1FFF0000;    // F405 ROM bootloader

static void backupAccess(bool on)
{
    if (on) {
        RCC->APB1ENR |= RCC_APB1ENR_PWREN;
        (void)RCC->APB1ENR;
        PWR->CR |= PWR_CR_DBP;
    } else {
        PWR->CR &= ~PWR_CR_DBP;
    }
}

void rebootToBootloader()
{
    __disable_irq();
    backupAccess(true);
    RTC->BKP0R = BOOTLOADER_MAGIC;
    NVIC_SystemReset();
    while (true) {
    }
}

static void checkBootloader()
{
    if (RTC->BKP0R != BOOTLOADER_MAGIC)
        return;
    backupAccess(true);
    RTC->BKP0R = 0;
    backupAccess(false);
    SysTick->CTRL = 0; // HAL_Init() already started it
    SysTick->VAL = 0;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;
    SYSCFG->MEMRMP = SYSCFG_MEMRMP_MEM_MODE_0;
    uint32_t sp = *(volatile uint32_t *)SYSTEM_MEMORY;
    uint32_t pc = *(volatile uint32_t *)(SYSTEM_MEMORY + 4);
    __set_MSP(sp);
    ((void (*)())pc)();
    while (true) {
    }
}

} // namespace rpn42

// ---------------------------------------------------------------- clock
// Overrides the weak HSI-based SystemClock_Config of the generic F405RG variant:
// HSE 8 MHz / 8 * 336 / 2 = 168 MHz, / 7 = 48 MHz USB. HSI fallback if the crystal fails.
extern "C" void SystemClock_Config(void)
{
    rpn42::checkBootloader();

    RCC_OscInitTypeDef osc = {};
    RCC_ClkInitTypeDef clk = {};
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState = RCC_HSE_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = 8;
    osc.PLL.PLLN = 336;
    osc.PLL.PLLP = RCC_PLLP_DIV2;
    osc.PLL.PLLQ = 7;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        osc = {};
        osc.OscillatorType = RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_HSE;
        osc.HSEState = RCC_HSE_OFF;
        osc.HSIState = RCC_HSI_ON;
        osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
        osc.PLL.PLLState = RCC_PLL_ON;
        osc.PLL.PLLSource = RCC_PLLSOURCE_HSI;
        osc.PLL.PLLM = 16;
        osc.PLL.PLLN = 336;
        osc.PLL.PLLP = RCC_PLLP_DIV2;
        osc.PLL.PLLQ = 7;
        if (HAL_RCC_OscConfig(&osc) != HAL_OK)
            Error_Handler();
    }
    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV4;
    clk.APB2CLKDivider = RCC_HCLK_DIV2;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_5) != HAL_OK)
        Error_Handler();
}

// ---------------------------------------------------------------- stdout -> USB CDC + J4
// The core's default _write goes to the debug UART on PA0/PA1, which are the ADC pins here.
extern "C" int _write(int file, char *ptr, int len)
{
    if (file == 1 || file == 2) {
        Serial.write((const uint8_t *)ptr, len);
        rpn42::uart2.write((const uint8_t *)ptr, len);
    }
    return len;
}

namespace rpn42 {

// ---------------------------------------------------------------- RTC (LSE 32.768 kHz on PC14/PC15)
// VBAT is tied to 3V3: the RTC keeps running while the board has power (also across resets,
// DFU uploads and the calculator's "off"), not when the battery is unplugged.
// BKP1R marks "time was set"; BKP0R is the DFU marker.
static const uint32_t RTC_SET_MAGIC = 0x54494D45; // "TIME"
static const char *rtcSrc = "none";

static inline uint8_t bcd2bin(uint32_t v) { return (v >> 4) * 10 + (v & 15); }
static inline uint32_t bin2bcd(uint8_t v) { return ((v / 10) << 4) | (v % 10); }

static uint8_t weekday(uint16_t y, uint8_t m, uint8_t d) // 0 = Sunday (Sakamoto)
{
    static const uint8_t t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3)
        y--;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static bool rtcWriteCalendar(const DateTime &t)
{
    RTC->WPR = 0xCA;
    RTC->WPR = 0x53;
    RTC->ISR |= RTC_ISR_INIT;
    uint32_t t0 = millis();
    while (!(RTC->ISR & RTC_ISR_INITF))
        if (millis() - t0 > 100) {
            RTC->WPR = 0xFF;
            return false;
        }
    const bool lse = (RCC->BDCR & RCC_BDCR_RTCSEL) == RCC_BDCR_RTCSEL_0;
    // 1 Hz: LSE 32768 / 128 / 256, LSI ~32 kHz / 128 / 250
    RTC->PRER = lse ? 255 : 249;
    RTC->PRER |= 127u << 16;
    RTC->CR &= ~RTC_CR_FMT; // 24 h
    RTC->TR = bin2bcd(t.hour) << 16 | bin2bcd(t.min) << 8 | bin2bcd(t.sec);
    uint8_t wd = weekday(t.year, t.month, t.day);
    RTC->DR = bin2bcd(t.year % 100) << 16 | (uint32_t)(wd ? wd : 7) << 13 | bin2bcd(t.month) << 8 | bin2bcd(t.day);
    RTC->ISR &= ~RTC_ISR_INIT;
    RTC->ISR &= ~RTC_ISR_RSF;
    RTC->WPR = 0xFF;
    t0 = millis();
    while (!(RTC->ISR & RTC_ISR_RSF) && millis() - t0 < 100) {
    }
    return true;
}

static void rtcInit()
{
    backupAccess(true);
    const uint32_t bdcr = RCC->BDCR;
    if ((bdcr & RCC_BDCR_RTCEN) && (bdcr & RCC_BDCR_LSERDY) && (bdcr & RCC_BDCR_RTCSEL) == RCC_BDCR_RTCSEL_0 &&
        (RTC->ISR & RTC_ISR_INITS)) {
        rtcSrc = "LSE"; // already running from before the reset: keep the time
        RTC->WPR = 0xCA;
        RTC->WPR = 0x53;
        RTC->ISR &= ~RTC_ISR_RSF; // wait for the shadow registers before the first read
        RTC->WPR = 0xFF;
        uint32_t t0 = millis();
        while (!(RTC->ISR & RTC_ISR_RSF) && millis() - t0 < 100) {
        }
        return;
    }
    // (Re)start: backup domain reset (clock source can only be changed that way), then LSE.
    const uint32_t keep0 = RTC->BKP0R;
    RCC->BDCR |= RCC_BDCR_BDRST;
    RCC->BDCR &= ~RCC_BDCR_BDRST;
    RTC->BKP0R = keep0;
    RCC->BDCR |= RCC_BDCR_LSEON;
    uint32_t t0 = millis();
    while (!(RCC->BDCR & RCC_BDCR_LSERDY) && millis() - t0 < 3000) { // crystal start-up: up to ~2 s
    }
    if (RCC->BDCR & RCC_BDCR_LSERDY) {
        RCC->BDCR = (RCC->BDCR & ~RCC_BDCR_RTCSEL) | RCC_BDCR_RTCSEL_0;
        rtcSrc = "LSE";
    } else { // crystal not running: LSI (+-5 %), so at least the clock ticks
        RCC->BDCR &= ~RCC_BDCR_LSEON;
        RCC->CSR |= RCC_CSR_LSION;
        t0 = millis();
        while (!(RCC->CSR & RCC_CSR_LSIRDY) && millis() - t0 < 100) {
        }
        RCC->BDCR = (RCC->BDCR & ~RCC_BDCR_RTCSEL) | RCC_BDCR_RTCSEL_1;
        rtcSrc = "LSI";
    }
    RCC->BDCR |= RCC_BDCR_RTCEN;
    rtcWriteCalendar(DateTime{2026, 1, 1, 0, 0, 0, 0, 0});
}

void rtcGet(DateTime &t)
{
    // Reading SSR locks TR/DR (shadow) until DR is read: read exactly once in this order.
    // (An extra SSR read after DR would lock them again before the next shadow update.)
    const uint32_t ssr = RTC->SSR;
    const uint32_t tr = RTC->TR;
    const uint32_t dr = RTC->DR;
    const uint32_t prediv = RTC->PRER & 0x7FFF;
    t.year = 2000 + bcd2bin(dr >> 16 & 0xFF);
    t.month = bcd2bin(dr >> 8 & 0x1F);
    t.day = bcd2bin(dr & 0x3F);
    t.hour = bcd2bin(tr >> 16 & 0x3F);
    t.min = bcd2bin(tr >> 8 & 0x7F);
    t.sec = bcd2bin(tr & 0x7F);
    t.cs = ssr <= prediv ? (prediv - ssr) * 100 / (prediv + 1) : 0;
    t.wday = (dr >> 13 & 7) % 7; // RTC 1..7 = Mon..Sun -> 0 = Sunday
}

bool rtcSet(const DateTime &t)
{
    if (t.year < 2000 || t.year > 2099 || t.month < 1 || t.month > 12 || t.day < 1 || t.day > 31 ||
        t.hour > 23 || t.min > 59 || t.sec > 59)
        return false;
    backupAccess(true);
    bool ok = rtcWriteCalendar(t);
    if (ok)
        RTC->BKP1R = RTC_SET_MAGIC;
    return ok;
}

bool rtcIsSet() { return RTC->BKP1R == RTC_SET_MAGIC; }
const char *rtcSource() { return rtcSrc; }


// ---------------------------------------------------------------- LEDs: TIM2_CH3 PWM + DMA1 Stream1 Ch3
static const uint16_t T0H_NS = 300, T1H_NS = 600, BIT_NS = 1250; // SK6805
static const uint16_t DMA_LEAD = 2, DMA_TRAIL = 80;              // low slots, reset > 80 us
static const uint16_t DMA_SLOTS = DMA_LEAD + LED_COUNT * 24 + DMA_TRAIL;
static uint32_t dmaBuf[DMA_SLOTS]; // 32-bit: TIM2 is 32 bit, 16-bit DMA writes get duplicated
static uint8_t ledPx[LED_COUNT * 3]; // GRB wire order
static inline uint32_t timTicks(uint16_t ns) { return (uint32_t)ns * 84 / 1000; } // TIM2 @ 84 MHz

static void dmaInit()
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_DMA1EN;
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
    (void)RCC->APB1ENR;
    TIM2->CR1 = 0;
    TIM2->DIER = 0;
    TIM2->PSC = 0;
    TIM2->ARR = timTicks(BIT_NS) - 1;
    TIM2->CCR3 = 0;
    TIM2->CCMR2 = (TIM2->CCMR2 & ~0xFFu) | (6u << TIM_CCMR2_OC3M_Pos) | TIM_CCMR2_OC3PE;
    TIM2->CCER |= TIM_CCER_CC3E;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->SR = 0;
    TIM2->DIER = TIM_DIER_UDE;
    TIM2->CNT = 0;
    TIM2->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
    GPIOB->OSPEEDR |= (3u << (10 * 2));
    GPIOB->AFR[1] = (GPIOB->AFR[1] & ~(0xFu << ((10 - 8) * 4))) | (1u << ((10 - 8) * 4));
    GPIOB->MODER = (GPIOB->MODER & ~(3u << (10 * 2))) | (2u << (10 * 2));
}

static void dmaWait()
{
    if (!(DMA1_Stream1->CR & DMA_SxCR_EN))
        return;
    uint32_t t0 = micros();
    while (!(DMA1->LISR & DMA_LISR_TCIF1) && micros() - t0 < 3000)
        ;
    delayMicroseconds(5);
}

static void dmaSend(const uint8_t *px)
{
    DMA_Stream_TypeDef *st = DMA1_Stream1;
    dmaWait();
    st->CR &= ~DMA_SxCR_EN;
    while (st->CR & DMA_SxCR_EN)
        ;
    const uint32_t t0 = timTicks(T0H_NS), t1 = timTicks(T1H_NS);
    uint32_t *b = dmaBuf;
    for (uint16_t i = 0; i < DMA_LEAD; i++)
        *b++ = 0;
    for (uint16_t i = 0; i < LED_COUNT * 3; i++)
        for (uint8_t m = 0x80; m; m >>= 1)
            *b++ = (px[i] & m) ? t1 : t0;
    for (uint16_t i = 0; i < DMA_TRAIL; i++)
        *b++ = 0;
    DMA1->LIFCR = DMA_LIFCR_CFEIF1 | DMA_LIFCR_CDMEIF1 | DMA_LIFCR_CTEIF1 | DMA_LIFCR_CHTIF1 | DMA_LIFCR_CTCIF1;
    st->PAR = (uint32_t)&TIM2->CCR3;
    st->M0AR = (uint32_t)dmaBuf;
    st->NDTR = DMA_SLOTS;
    st->FCR = 0;
    st->CR = (3u << DMA_SxCR_CHSEL_Pos) | DMA_SxCR_PL_1 | DMA_SxCR_MSIZE_1 | DMA_SxCR_PSIZE_1 |
             DMA_SxCR_MINC | DMA_SxCR_DIR_0;
    st->CR |= DMA_SxCR_EN;
}

void ledSet(uint16_t i, uint8_t r, uint8_t g, uint8_t b)
{
    if (i >= LED_COUNT)
        return;
    ledPx[i * 3] = g;
    ledPx[i * 3 + 1] = r;
    ledPx[i * 3 + 2] = b;
}

void ledFill(uint8_t r, uint8_t g, uint8_t b)
{
    for (uint16_t i = 0; i < LED_COUNT; i++)
        ledSet(i, r, g, b);
}

// Blank-first: the LEDs misread data while they are lit (synchronous PWM current pulses bounce
// V-LED/GND). Send black first, then the real frame through dark LEDs.
void ledShow()
{
    static const uint8_t black[LED_COUNT * 3] = {};
    dmaSend(black);
    dmaWait();
    dmaSend(ledPx);
}

void boost(bool on)
{
    digitalWrite(PIN_BOOST_EN, on ? HIGH : LOW);
    delay(on ? 50 : 5); // Q1 soft start + SK6805 power-up
}

float vbat() { return analogRead(PIN_BAT_SENSE) * (3.3f / 4095.0f) * 2.0f; }
float vbus() { return analogRead(PIN_VBUS_DET) * (3.3f / 4095.0f) / 0.6f; }

void oledBegin()
{
    SPI.setMOSI(PA7);
    SPI.setMISO(PA6);
    SPI.setSCLK(PA5);
    oled.begin();
    oled.setContrast(160);
}

// ---------------------------------------------------------------- keys
// No diodes: drive only the active row low, all other rows hi-Z; columns pulled up.
static bool keyState[NROWS][NCOLS];
static uint8_t keyCnt[NROWS][NCOLS];
static KeyEvent evQueue[8];
static uint8_t evHead = 0, evTail = 0;

static void scanOnce()
{
    for (uint8_t r = 0; r < NROWS; r++) {
        pinMode(ROW_PINS[r], OUTPUT);
        digitalWrite(ROW_PINS[r], LOW);
        delayMicroseconds(10);
        for (uint8_t c = 0; c < NCOLS; c++) {
            bool down = digitalRead(COL_PINS[c]) == LOW;
            if (down == keyState[r][c]) {
                keyCnt[r][c] = 0;
                continue;
            }
            if (++keyCnt[r][c] < 3) // 3 scans (~15 ms) debounce
                continue;
            keyCnt[r][c] = 0;
            keyState[r][c] = down;
            uint8_t next = (evHead + 1) % 8;
            if (next != evTail) {
                evQueue[evHead] = {r, c, down};
                evHead = next;
            }
        }
        pinMode(ROW_PINS[r], INPUT);
    }
}

bool pollKey(KeyEvent &ev)
{
    static uint32_t tScan = 0;
    uint32_t now = millis();
    if (now - tScan >= 5) {
        tScan = now;
        scanOnce();
    }
    if (evTail == evHead)
        return false;
    ev = evQueue[evTail];
    evTail = (evTail + 1) % 8;
    return true;
}

bool anyKeyActivity()
{
    static uint32_t tScan = 0;
    uint32_t now = millis();
    if (now - tScan >= 5) {
        tScan = now;
        scanOnce();
    }
    return evTail != evHead;
}

// ---------------------------------------------------------------- init
void boardInit()
{
    pinMode(PIN_BOOST_EN, OUTPUT);
    digitalWrite(PIN_BOOST_EN, LOW);
    pinMode(PIN_LED_DATA, OUTPUT);
    digitalWrite(PIN_LED_DATA, LOW);
    for (auto p : ROW_PINS)
        pinMode(p, INPUT);
    for (auto p : COL_PINS)
        pinMode(p, INPUT_PULLUP);
    analogReadResolution(12);

    Serial.begin(115200); // USB CDC
    uart2.begin(115200);  // J4

    oledBegin();
    dmaInit();
    boost(true);
    rtcInit();
}

} // namespace rpn42

#endif // ENV_RPN42
