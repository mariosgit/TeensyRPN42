/**
 * TeensyRPN42 board bring-up test (STM32F405RGT6).
 *
 * Build/flash:  pio run -e bringup -t upload      (first time / hung firmware: BOOT0 + RESET)
 * Monitor:      USB CDC (Serial) or J4 USART2 (PA2 TX / PA3 RX), 115200 baud
 *
 * Sequence:
 *   1. Clock: HSE 8 MHz -> 168 MHz (falls back to HSI if the crystal does not start)
 *   2. OLED (SSD1322 256x64, 4-wire SPI1) splash
 *   3. Boost on (PC3, stays on), LED chase D1..D38 one by one, then R / G / B / W on all
 *   4. Loop: LED mode (default steady warm white, level 2), pressed keys light up white,
 *      OLED shows key + voltages + LED mode
 *
 * Serial commands (h = full list): 0 off, 1-8 solid colours, r/p/w/s/t/n animations,
 * +/- brightness, >/< speed, x refresh-vs-send-once, d LED driver, c chase, b boost, ? status,
 * B or dfu<Enter> = reboot into the ROM bootloader (pio upload does this via tools/dfu_upload.py)
 */

#include <Arduino.h>
#include <SPI.h>
#include <U8g2lib.h>
#include <Adafruit_NeoPixel.h>

// ---------------------------------------------------------------- pins
static const uint32_t PIN_BOOST_EN = PC3;  // high = 5 V boost on
static const uint32_t PIN_LED_DATA = PB10; // -> 74AHCT1G125 -> D1
static const uint32_t PIN_BAT_SENSE = PA0; // Vbat / 2
static const uint32_t PIN_VBUS_DET = PA1;  // Vbus * 150k / 250k
static const uint32_t PIN_OLED_CS = PA4;
static const uint32_t PIN_OLED_DC = PC4;   // OLED reset is tied to NRST

static const uint8_t NROWS = 7, NCOLS = 6;
static const uint32_t ROW_PINS[NROWS] = {PA9, PA10, PD2, PC12, PC11, PC10, PA15};
static const uint32_t COL_PINS[NCOLS] = {PC7, PC8, PC9, PB5, PB6, PB7};

// HP-42S style layout, [row][col]; nullptr = no switch at that matrix position.
// Row 3: ENTER is 2u on COL0 (no COL1). Rows 4..7 have no COL3 switch.
static const char *const KEY_NAMES[NROWS][NCOLS] = {
    {"SIG+", "1/x", "SQRT", "LOG", "LN", "XEQ"},
    {"STO", "RCL", "RDN", "SIN", "COS", "TAN"},
    {"ENTER", nullptr, "x<>y", "+/-", "E", "<-"},
    {"UP", "7", "8", nullptr, "9", "/"},
    {"DOWN", "4", "5", nullptr, "6", "*"},
    {"SHIFT", "1", "2", nullptr, "3", "-"},
    {"EXIT", "0", ".", nullptr, "R/S", "+"},
};
static const char *keyName(uint8_t r, uint8_t c) { return KEY_NAMES[r][c]; }

// LED chain index (D1 = 0) for each key, -1 = none. Chain runs left->right on every row.
// ENTER: D14 (13); D13 (12) lights the left side of the 2u ENTER cap.
static const int8_t KEY_LED[NROWS][NCOLS] = {
    {0, 1, 2, 3, 4, 5},
    {6, 7, 8, 9, 10, 11},
    {13, -1, 14, 15, 16, 17},
    {18, 19, 20, -1, 21, 22},
    {23, 24, 25, -1, 26, 27},
    {28, 29, 30, -1, 31, 32},
    {33, 34, 35, -1, 36, 37},
};

static const uint16_t LED_COUNT = 38;
static const uint8_t LED_TEST = 4;    // chase / colour test level (low: power glitch hunt)
static const uint8_t LED_KEY = 16;    // pressed key
static const uint16_t LED_MAX_MA = 200; // limiter: estimated LED current at 5 V

// ---------------------------------------------------------------- objects
Adafruit_NeoPixel strip(LED_COUNT, PIN_LED_DATA, NEO_GRB + NEO_KHZ800);
U8G2_SSD1322_NHD_256X64_F_4W_HW_SPI oled(U8G2_R2, // R2: module is mounted rotated 180°
    PIN_OLED_CS, PIN_OLED_DC, U8X8_PIN_NONE);
HardwareSerial uart2(PA3, PA2); // J4

volatile uint8_t g_clockSrc = 0; // 1 = HSE, 2 = HSI fallback (set before setup())

// ---------------------------------------------------------------- ROM bootloader (DFU) by command
// 'B' or "dfu<Enter>" on the console: rebootToBootloader() leaves a marker in an RTC backup
// register and resets. The next start sees it in SystemClock_Config() (before any clock change,
// only HAL_Init/SysTick ran), clears it and jumps into the ST ROM bootloader (USB DFU 0483:df11),
// as with BOOT0 high. tools/dfu_upload.py uses this for 'pio run -e bringup -t upload'.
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

[[noreturn]] static void rebootToBootloader()
{
    __disable_irq();
    backupAccess(true);
    RTC->BKP0R = BOOTLOADER_MAGIC;
    NVIC_SystemReset(); // clean reset first: no clocks, DMA or USB left running
}

static void checkBootloader()
{
    if (RTC->BKP0R != BOOTLOADER_MAGIC)
        return;
    backupAccess(true);
    RTC->BKP0R = 0; // once only: the next reset starts the firmware again
    backupAccess(false);

    // HAL_Init() already started SysTick: stop it and drop a pending tick
    SysTick->CTRL = 0;
    SysTick->VAL = 0;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;

    // Map system memory to 0 (as with BOOT0) and start it from its own vector table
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

// ---------------------------------------------------------------- clock
// Overrides the weak HSI-based SystemClock_Config of the generic F405RG variant.
extern "C" void SystemClock_Config(void)
{
    checkBootloader(); // 'B' / "dfu" command: into the ROM bootloader, clocks still at reset state
    RCC_OscInitTypeDef osc = {};
    RCC_ClkInitTypeDef clk = {};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    // HSE 8 MHz / 8 * 336 / 2 = 168 MHz, / 7 = 48 MHz USB
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState = RCC_HSE_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = 8;
    osc.PLL.PLLN = 336;
    osc.PLL.PLLP = RCC_PLLP_DIV2;
    osc.PLL.PLLQ = 7;
    if (HAL_RCC_OscConfig(&osc) == HAL_OK) {
        g_clockSrc = 1;
    } else {
        // Crystal did not start: HSI 16 MHz / 16 * 336 / 2 (USB will be unreliable)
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
        g_clockSrc = 2;
    }

    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV4;
    clk.APB2CLKDivider = RCC_HCLK_DIV2;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_5) != HAL_OK)
        Error_Handler();
}

// ---------------------------------------------------------------- log to USB + J4
static void logf(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    Serial.print(buf);
    uart2.print(buf);
}

// ---------------------------------------------------------------- state
static bool boostOn = false;
static bool keyState[NROWS][NCOLS];
static uint8_t keyCnt[NROWS][NCOLS];
static char lastKey[32] = "-";
static uint32_t keyPresses = 0;
static float vbat = 0, vbus = 0;
static char status[48] = "";

static void setBoost(bool on)
{
    boostOn = on;
    digitalWrite(PIN_BOOST_EN, on ? HIGH : LOW);
    delay(on ? 50 : 5); // soft-start of Q1 + boost, then SK6805 power-up
    logf("Boost %s\r\n", on ? "ON" : "OFF");
}

static void readVoltages()
{
    const float k = 3.3f / 4095.0f;
    vbat = analogRead(PIN_BAT_SENSE) * k * 2.0f;
    vbus = analogRead(PIN_VBUS_DET) * k / 0.6f;
}

// ---------------------------------------------------------------- OLED
static void drawScreen()
{
    char line[48];
    oled.clearBuffer();
    oled.setFont(u8g2_font_7x14B_tf);
    oled.drawStr(0, 12, "RPN42 bring-up");
    oled.setFont(u8g2_font_6x10_tf);
    snprintf(line, sizeof line, "%s %luMHz", g_clockSrc == 1 ? "HSE" : "HSI!", SystemCoreClock / 1000000UL);
    oled.drawStr(150, 10, line);

    snprintf(line, sizeof line, "Vbat %.2fV  Vbus %.2fV  5V %s", vbat, vbus, boostOn ? "on" : "off");
    oled.drawStr(0, 26, line);
    oled.drawStr(0, 38, status);

    oled.setFont(u8g2_font_7x14B_tf);
    snprintf(line, sizeof line, "Key: %s", lastKey);
    oled.drawStr(0, 56, line);
    oled.setFont(u8g2_font_6x10_tf);
    snprintf(line, sizeof line, "#%lu", keyPresses);
    oled.drawStr(200, 56, line);

    // Mini matrix: one box per matrix position, filled when pressed
    for (uint8_t r = 0; r < NROWS; r++)
        for (uint8_t c = 0; c < NCOLS; c++) {
            if (!keyName(r, c))
                continue;
            int x = 214 + c * 7, y = 14 + r * 5;
            if (keyState[r][c])
                oled.drawBox(x, y, 6, 4);
            else
                oled.drawFrame(x, y, 6, 4);
        }
    oled.sendBuffer();
}

// ---------------------------------------------------------------- LED drivers
// 0 = Adafruit library bit-bang (1: 0.8/0.45 us, marginal for SK6805)
// 1 = tuned bit-bang with DWT cycle counter (0: 0.3 us high, 1: 0.6 us high, 1.25 us bit)
// 2 = TIM2_CH3 PWM on PB10 + DMA1 Stream1 Ch3 (TIM2_UP), same timing, no IRQ blocking
enum LedDriver : uint8_t { DRV_ADAFRUIT, DRV_BITBANG, DRV_DMA };
static const char *const DRV_NAMES[] = {"adafruit", "bitbang", "dma"};
static LedDriver ledDriver = DRV_DMA;

static const uint16_t DMA_LEAD = 2, DMA_TRAIL = 80; // low slots before / after (reset >80 us)
static const uint16_t DMA_SLOTS = DMA_LEAD + LED_COUNT * 24 + DMA_TRAIL;
// 32-bit slots: TIM2 is a 32-bit timer, a 16-bit DMA write to CCR3 gets duplicated into both
// halves on the bus (0x0019 -> 0x00190019 > ARR = output stuck high)
static uint32_t dmaBuf[DMA_SLOTS]; // in SRAM (not CCM), DMA-accessible
// Live-adjustable bit timing (ns), used by the dma and bitbang drivers
static uint16_t tT0H = 300, tT1H = 600, tBit = 1250;
struct TimingPreset { uint16_t t0, t1, bit; const char *name; };
static const TimingPreset PRESETS[] = {
    {300, 600, 1250, "SK6805 nominal"}, {400, 800, 1250, "WS2812B / adafruit"},
    {250, 700, 1250, "short0 long1"},   {350, 900, 1500, "slow 667 kHz"},
    {300, 750, 2000, "very slow 500 kHz"}, {220, 580, 1100, "fast"}};
static uint8_t presetIdx = 0;
static inline uint32_t timTicks(uint16_t ns) { return (uint32_t)ns * 84 / 1000; } // TIM2 @ 84 MHz

static void dmaInit()
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_DMA1EN;
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
    (void)RCC->APB1ENR;

    TIM2->CR1 = 0;
    TIM2->DIER = 0;
    TIM2->PSC = 0;
    TIM2->ARR = timTicks(tBit) - 1;
    TIM2->CCR3 = 0;
    TIM2->CCMR2 = (TIM2->CCMR2 & ~0xFFu) | (6u << TIM_CCMR2_OC3M_Pos) | TIM_CCMR2_OC3PE; // PWM1
    TIM2->CCER |= TIM_CCER_CC3E;
    TIM2->EGR = TIM_EGR_UG; // load preload registers (before UDE, so no DMA request)
    TIM2->SR = 0;
    TIM2->DIER = TIM_DIER_UDE;
    TIM2->CNT = 0;
    TIM2->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN; // runs forever, CCR3 = 0 -> line low

    // PB10 -> AF1 (TIM2_CH3), push-pull, high speed
    GPIOB->OSPEEDR |= (3u << (10 * 2));
    GPIOB->AFR[1] = (GPIOB->AFR[1] & ~(0xFu << ((10 - 8) * 4))) | (1u << ((10 - 8) * 4));
    GPIOB->MODER = (GPIOB->MODER & ~(3u << (10 * 2))) | (2u << (10 * 2));
}

static void dmaShow(const uint8_t *px)
{
    DMA_Stream_TypeDef *st = DMA1_Stream1;
    if (st->CR & DMA_SxCR_EN) { // previous frame still running?
        uint32_t t0 = micros();
        while (!(DMA1->LISR & DMA_LISR_TCIF1) && micros() - t0 < 3000)
            ;
    }
    st->CR &= ~DMA_SxCR_EN;
    while (st->CR & DMA_SxCR_EN)
        ;

    const uint32_t t0 = timTicks(tT0H), t1 = timTicks(tT1H);
    TIM2->ARR = timTicks(tBit) - 1; // preloaded, applies from the next period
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
    st->FCR = 0; // direct mode
    st->CR = (3u << DMA_SxCR_CHSEL_Pos) | DMA_SxCR_PL_1 | DMA_SxCR_MSIZE_1 | DMA_SxCR_PSIZE_1 |
             DMA_SxCR_MINC | DMA_SxCR_DIR_0;
    st->CR |= DMA_SxCR_EN; // next TIM2 update starts streaming CCR3 values
}

static void bitbangShow(const uint8_t *px)
{
    const uint32_t mhz = SystemCoreClock / 1000000;
    const uint32_t P = tBit * mhz / 1000;
    const uint32_t H0 = tT0H * mhz / 1000;
    const uint32_t H1 = tT1H * mhz / 1000;
    volatile uint32_t *bsrr = &GPIOB->BSRR;
    const uint32_t set = 1u << 10, clr = 1u << (10 + 16);

    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    noInterrupts();
    uint32_t start = DWT->CYCCNT;
    for (uint16_t i = 0; i < LED_COUNT * 3; i++) {
        uint8_t v = px[i];
        for (uint8_t m = 0x80; m; m >>= 1) {
            uint32_t h = (v & m) ? H1 : H0;
            *bsrr = set;
            while (DWT->CYCCNT - start < h)
                ;
            *bsrr = clr;
            while (DWT->CYCCNT - start < P)
                ;
            start += P;
        }
    }
    interrupts();
    delayMicroseconds(100); // latch
}

static void ledDriverSelect(LedDriver d)
{
    // stop the DMA path and give PB10 back to GPIO
    DMA1_Stream1->CR &= ~DMA_SxCR_EN;
    TIM2->CR1 = 0;
    TIM2->DIER = 0;
    pinMode(PIN_LED_DATA, OUTPUT);
    digitalWrite(PIN_LED_DATA, LOW);
    delayMicroseconds(100);

    ledDriver = d;
    if (d == DRV_DMA)
        dmaInit();
}

// Blank-first: the LEDs misread data while they are lit (their synchronous PWM current pulses
// disturb V-LED/GND; verified on camera with the blink test). So first send an all-black frame
// (if that one gets corrupted, the wrong LED is only on for ~1.4 ms), then the real frame,
// which then travels through dark LEDs and arrives clean.
static bool blankFirst = true;

static void dmaWait()
{
    if (!(DMA1_Stream1->CR & DMA_SxCR_EN))
        return;
    uint32_t t0 = micros();
    while (!(DMA1->LISR & DMA_LISR_TCIF1) && micros() - t0 < 3000)
        ;
    delayMicroseconds(5); // last slot still on the wire
}

static void driverShow(const uint8_t *px)
{
    switch (ledDriver) {
    case DRV_ADAFRUIT: {
        static uint8_t save[LED_COUNT * 3];
        uint8_t *p = strip.getPixels();
        if (px != p) { // zero frame through the library: swap buffers
            memcpy(save, p, sizeof save);
            memcpy(p, px, sizeof save);
            strip.show();
            memcpy(p, save, sizeof save);
        } else
            strip.show();
        break;
    }
    case DRV_BITBANG: bitbangShow(px); break;
    case DRV_DMA: dmaShow(px); break;
    }
}

static void ledShow()
{
    if (blankFirst) {
        static const uint8_t black[LED_COUNT * 3] = {};
        driverShow(black);
        if (ledDriver == DRV_DMA)
            dmaWait(); // includes the 100 us reset (trailing slots)
        else
            delayMicroseconds(300);
    }
    driverShow(strip.getPixels());
}

// ---------------------------------------------------------------- LEDs
enum LedMode : uint8_t { M_OFF, M_SOLID, M_RAINBOW, M_RAINBOW_STATIC, M_BREATHE, M_SCANNER, M_TWINKLE, M_WALK, M_BLINK, M_ROW };
static const char *const MODE_NAMES[] = {"off", "solid", "rainbow", "rainbow static",
                                         "breathe", "scanner", "twinkle", "walk", "blink", "row"};
struct Rgb { uint8_t r, g, b; const char *name; };
static const Rgb COLORS[] = {{255, 255, 255, "white"}, {255, 0, 0, "red"},    {0, 255, 0, "green"},
                             {0, 0, 255, "blue"},      {255, 120, 20, "warm"}, {0, 255, 255, "cyan"},
                             {255, 0, 255, "magenta"}, {255, 200, 0, "yellow"}};
static const uint8_t NCOLORS = sizeof COLORS / sizeof COLORS[0];
static const uint8_t LEVELS[] = {1, 2, 4, 8, 16, 32, 64, 96, 128, 192, 255};
static const uint8_t NLEVELS = sizeof LEVELS;
static const uint8_t SPEEDS[] = {1, 2, 4, 8, 16};
static const uint8_t NSPEEDS = sizeof SPEEDS;

static LedMode ledMode = M_SOLID;
static uint8_t colorIdx = 4; // warm
static uint8_t levelIdx = 1; // 2 (LEVELS: 1 2 4 8 16 32 ...)
static uint8_t speedIdx = 1;
// NOTE: constant refresh can cause LED glitches: every frame sent while the LEDs are lit risks
// corrupted bits (PWM current pulses bounce V-LED/GND). Blank-first mostly hides it; the real
// firmware should only send frames on changes. Toggle with 'x'.
static bool ledRefresh = true; // false: static frames are sent only once
static bool ledDirty = true;
static bool ledLimited = false;
static uint8_t rowIdx = 0; // M_ROW: 0..6

static bool modeAnimated() { return ledMode >= M_RAINBOW && ledMode != M_RAINBOW_STATIC && ledMode != M_BLINK && ledMode != M_ROW; }

static void updateLedStatus()
{
    const char *col = (ledMode == M_SOLID || ledMode == M_BREATHE || ledMode == M_SCANNER ||
                       ledMode == M_TWINKLE || ledMode == M_WALK || ledMode == M_BLINK || ledMode == M_ROW) ? COLORS[colorIdx].name : "";
    snprintf(status, sizeof status, "LED %s %s L%u%s%s [%s]", MODE_NAMES[ledMode], col, LEVELS[levelIdx],
             modeAnimated() ? "" : (ledRefresh ? " 30ms" : " 1x"), ledLimited ? " LIM" : "",
             DRV_NAMES[ledDriver]);
    ledDirty = true;
}

static void logLedStatus()
{
    updateLedStatus();
    logf("%s, speed x%u, %s, driver %s, blank-first %s, boost %s\r\n", status, SPEEDS[speedIdx],
         ledRefresh ? "refresh every 30 ms" : "static frames sent once", DRV_NAMES[ledDriver],
         blankFirst ? "on" : "off", boostOn ? "on" : "off");
}

static inline uint8_t scale8(uint8_t c, uint8_t lvl) { return (uint16_t)c * lvl / 255; }

static void ledChase()
{
    if (!boostOn)
        setBoost(true);
    logf("LED chase: D1..D%u, watch where it stops\r\n", LED_COUNT);
    for (uint16_t i = 0; i < LED_COUNT; i++) {
        strip.clear();
        strip.setPixelColor(i, LED_TEST, LED_TEST, LED_TEST);
        ledShow();
        snprintf(status, sizeof status, "LED chase: D%u", i + 1);
        drawScreen();
        delay(150);
    }
    const struct { uint8_t r, g, b; const char *n; } cols[] = {
        {LED_TEST, 0, 0, "red"}, {0, LED_TEST, 0, "green"}, {0, 0, LED_TEST, "blue"},
        {LED_TEST, LED_TEST, LED_TEST, "white"}};
    for (auto &c : cols) {
        strip.fill(strip.Color(c.r, c.g, c.b));
        ledShow();
        snprintf(status, sizeof status, "All LEDs %s", c.n);
        logf("All LEDs %s\r\n", c.n);
        drawScreen();
        delay(700);
    }
    strip.clear();
    ledShow();
    updateLedStatus();
}

static void renderFrame(uint32_t now)
{
    const uint8_t lvl = LEVELS[levelIdx];
    const uint8_t spd = SPEEDS[speedIdx];
    const Rgb &c = COLORS[colorIdx];
    const uint32_t col = strip.Color(scale8(c.r, lvl), scale8(c.g, lvl), scale8(c.b, lvl));

    switch (ledMode) {
    case M_OFF:
        strip.clear();
        break;
    case M_SOLID:
        strip.fill(col);
        break;
    case M_RAINBOW:
    case M_RAINBOW_STATIC: {
        uint16_t base = ledMode == M_RAINBOW ? (uint16_t)(now * 4 * spd) : 0;
        for (uint16_t i = 0; i < LED_COUNT; i++)
            strip.setPixelColor(i, strip.ColorHSV(base + i * (65536 / LED_COUNT), 255, lvl));
        break;
    }
    case M_BREATHE: {
        uint8_t s = Adafruit_NeoPixel::sine8((uint8_t)(now * spd / 8)); // 2 s period at x1
        uint8_t l = scale8(lvl, s);
        strip.fill(strip.Color(scale8(c.r, l), scale8(c.g, l), scale8(c.b, l)));
        break;
    }
    case M_SCANNER: {
        uint32_t t = (now * spd / 60) % (2 * (LED_COUNT - 1));
        int pos = t < LED_COUNT ? (int)t : (int)(2 * (LED_COUNT - 1) - t);
        for (int i = 0; i < LED_COUNT; i++) {
            int d = abs(i - pos);
            uint8_t l = d == 0 ? lvl : d == 1 ? lvl / 4 : d == 2 ? lvl / 16 : 0;
            strip.setPixelColor(i, scale8(c.r, l), scale8(c.g, l), scale8(c.b, l));
        }
        break;
    }
    case M_TWINKLE:
        for (uint16_t i = 0; i < LED_COUNT; i++) { // fade
            uint32_t p = strip.getPixelColor(i);
            strip.setPixelColor(i, ((p >> 16) & 0xFF) * 7 / 8, ((p >> 8) & 0xFF) * 7 / 8, (p & 0xFF) * 7 / 8);
        }
        if (random(100) < 10 * spd)
            strip.setPixelColor(random(LED_COUNT), col);
        break;
    case M_BLINK: // 1 s lit / 1 s black, each frame sent once: lit LEDs that stay on in the black phase
                  // were corrupted while all LEDs were lit (load), not by 1-bits in the data
        if ((now / 1000) & 1)
            strip.clear();
        else
            strip.fill(col);
        break;
    case M_ROW: { // only one key row lit (supply drop test: compare rows lit alone vs all lit)
        static const uint8_t ROW_FIRST[8] = {0, 6, 12, 18, 23, 28, 33, 38};
        strip.clear();
        for (uint16_t i = ROW_FIRST[rowIdx]; i < ROW_FIRST[rowIdx + 1]; i++)
            strip.setPixelColor(i, col);
        break;
    }
    case M_WALK: { // one LED walking along the chain, D number on the OLED
        uint16_t i = (now * spd / 400) % LED_COUNT;
        strip.clear();
        strip.setPixelColor(i, col);
        snprintf(status, sizeof status, "LED walk: D%u", i + 1);
        break;
    }
    }
}

static void applyKeysAndLimit()
{
    for (uint8_t r = 0; r < NROWS; r++)
        for (uint8_t c = 0; c < NCOLS; c++)
            if (keyState[r][c] && KEY_LED[r][c] >= 0) {
                strip.setPixelColor(KEY_LED[r][c], LED_KEY, LED_KEY, LED_KEY);
            }

    // Rough current estimate: ~12 mA per channel at 255, ~1 mA idle per LED
    uint32_t sum = 0;
    const uint8_t *px = strip.getPixels();
    for (uint16_t i = 0; i < LED_COUNT * 3; i++)
        sum += px[i];
    uint32_t ma = sum * 12 / 255 + LED_COUNT;
    bool lim = ma > LED_MAX_MA;
    if (lim) {
        uint8_t *w = strip.getPixels();
        uint32_t k = (LED_MAX_MA - LED_COUNT) * 256 / (ma - LED_COUNT);
        for (uint16_t i = 0; i < LED_COUNT * 3; i++)
            w[i] = w[i] * k / 256;
    }
    if (lim != ledLimited) {
        ledLimited = lim;
        logf("Current limiter %s (est. %lu mA)\r\n", lim ? "ACTIVE" : "off", ma);
        if (ledMode != M_WALK)
            updateLedStatus();
    }
}

static void ledUpdate()
{
    if (!boostOn)
        return;
    static uint8_t blinkPhase = 2;
    if (ledMode == M_BLINK) {
        uint8_t ph = (millis() / 1000) & 1;
        if (ph != blinkPhase) {
            blinkPhase = ph;
            ledDirty = true;
        }
        if (!ledDirty)
            return;
    } else if (!modeAnimated() && !ledRefresh && !ledDirty)
        return; // static frame already sent once
    renderFrame(millis());
    applyKeysAndLimit();
    ledShow();
    ledDirty = false;
}

// ---------------------------------------------------------------- keys
// No diodes: drive only the active row low, all other rows hi-Z; columns pulled up.
static void keyAction(uint8_t r, uint8_t c); // row 1 LED controls, see below

static bool scanKeys()
{
    bool changed = false;
    int8_t pressR = -1, pressC = -1;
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
            changed = true;
            const char *n = keyName(r, c);
            logf("%s R%u C%u  %s%s\r\n", down ? "DOWN" : "up  ", r + 1, c, n ? n : "?",
                 n ? "" : "  (no switch here: short/ghost?)");
            if (down) {
                keyPresses++;
                snprintf(lastKey, sizeof lastKey, "%s (R%u C%u)", n ? n : "?", r + 1, c);
                pressR = r;
                pressC = c;
            }
        }
        pinMode(ROW_PINS[r], INPUT); // back to hi-Z
    }
    if (pressR >= 0)
        keyAction(pressR, pressC); // after the scan, with all rows back to hi-Z
    return changed;
}

// ---------------------------------------------------------------- serial commands
static void printHelp()
{
    logf("LED modes:  0 off | 1-8 solid: white red green blue warm cyan magenta yellow\r\n"
         "            r rainbow | p rainbow static | w breathe | s scanner | t twinkle | n walk\r\n"
         "            i blink (1 s lit / 1 s black, each sent once: load-glitch test)\r\n"
         "            g only one key row lit, press again for the next row (supply drop test)\r\n"
         "            (w/s/t/n use the last solid colour)\r\n"
         "Adjust:     + / - brightness | > / < speed | x static frames: refresh 30 ms <-> send once\r\n"
         "            z blank-first on/off (black frame before each frame: glitch workaround)\r\n"
         "Driver:     d cycle LED driver: adafruit -> bitbang (tuned) -> dma (TIM2 PWM)\r\n"
         "Timing:     [ ] T0H -/+25ns | { } T1H -/+25ns | ( ) bit -/+50ns | T next preset\r\n"
         "Other:      c chase test | b boost on/off | ? status | h help\r\n"
         "Firmware:   B or dfu<Enter> = reboot into the ROM bootloader (USB DFU)\r\n"
         "Keys row 1: SIG+ colour | 1/x mode | SQRT bright- | LOG bright+ | LN refresh/once | XEQ off/on\r\n");
}

static void logTiming()
{
    logf("timing: T0H %u ns, T1H %u ns, bit %u ns (T0L %u, T1L %u) [%s]%s\r\n", tT0H, tT1H, tBit,
         tBit - tT0H, tBit - tT1H, DRV_NAMES[ledDriver],
         ledDriver == DRV_ADAFRUIT ? "  (adafruit ignores this)" : "");
    ledDirty = true;
}

static void setMode(LedMode m)
{
    ledMode = m;
    if (m == M_TWINKLE)
        strip.clear();
    logLedStatus();
}

static void enterDfu()
{
    logf("rebooting into DFU (0483:df11)\r\n");
    Serial.flush();
    uart2.flush();
    delay(100); // let USB CDC send the reply
    rebootToBootloader();
}

// Row 1 keys control the LEDs (no terminal needed)
//   SIG+ next colour | 1/x next mode | SQRT bright- | LOG bright+ | LN refresh/once | XEQ LEDs off/on
static void keyAction(uint8_t r, uint8_t c)
{
    static const LedMode MODE_CYCLE[] = {M_SOLID, M_RAINBOW, M_RAINBOW_STATIC, M_BREATHE, M_SCANNER,
                                         M_TWINKLE, M_WALK, M_BLINK, M_ROW};
    static LedMode lastMode = M_SOLID;
    if (r != 0)
        return;
    switch (c) {
    case 0: // SIG+
        colorIdx = (colorIdx + 1) % NCOLORS;
        logf("  -> colour %u %s\r\n", colorIdx + 1, COLORS[colorIdx].name);
        if (ledMode == M_OFF || ledMode == M_RAINBOW || ledMode == M_RAINBOW_STATIC)
            setMode(M_SOLID);
        else
            logLedStatus();
        break;
    case 1: { // 1/x
        uint8_t i = 0;
        while (i < sizeof MODE_CYCLE / sizeof MODE_CYCLE[0] && MODE_CYCLE[i] != ledMode)
            i++;
        LedMode m = MODE_CYCLE[(i + 1) % (sizeof MODE_CYCLE / sizeof MODE_CYCLE[0])];
        logf("  -> mode %s\r\n", MODE_NAMES[m]);
        setMode(m);
        break;
    }
    case 2: // SQRT
        if (levelIdx > 0) levelIdx--;
        logf("  -> brightness %u\r\n", LEVELS[levelIdx]);
        logLedStatus();
        break;
    case 3: // LOG
        if (levelIdx < NLEVELS - 1) levelIdx++;
        logf("  -> brightness %u\r\n", LEVELS[levelIdx]);
        logLedStatus();
        break;
    case 4: // LN
        ledRefresh = !ledRefresh;
        logf("  -> %s\r\n", ledRefresh ? "refresh every 30 ms" : "send once");
        logLedStatus();
        break;
    case 5: // XEQ
        if (ledMode != M_OFF) {
            lastMode = ledMode;
            logf("  -> LEDs off\r\n");
            setMode(M_OFF);
        } else {
            logf("  -> LEDs on (%s)\r\n", MODE_NAMES[lastMode]);
            setMode(lastMode);
        }
        break;
    }
}

static void handleSerial(Stream &s)
{
    static char line[8];
    static uint8_t len = 0;
    while (s.available()) {
        int ch = s.read();
        if (ch == '\r' || ch == '\n') { // "dfu<Enter>" as in mbamp2cube
            line[len] = 0;
            if (strcmp(line, "dfu") == 0)
                enterDfu();
            len = 0;
            continue;
        }
        if (len < sizeof line - 1)
            line[len++] = (char)ch;
        else
            len = 0;
        if (ch == 'B')
            enterDfu();
        if (ch >= '1' && ch < '1' + NCOLORS) {
            colorIdx = ch - '1';
            setMode(M_SOLID);
            continue;
        }
        switch (ch) {
        case '0': setMode(M_OFF); break;
        case 'r': setMode(M_RAINBOW); break;
        case 'p': setMode(M_RAINBOW_STATIC); break;
        case 'w': setMode(M_BREATHE); break;
        case 's': setMode(M_SCANNER); break;
        case 't': setMode(M_TWINKLE); break;
        case 'n': setMode(M_WALK); break;
        case 'i': setMode(M_BLINK); break;
        case 'g':
            if (ledMode == M_ROW)
                rowIdx = (rowIdx + 1) % 7;
            logf("row %u only\r\n", rowIdx + 1);
            setMode(M_ROW);
            break;
        case '+': case '=':
            if (levelIdx < NLEVELS - 1) levelIdx++;
            logLedStatus();
            break;
        case '-': case '_':
            if (levelIdx > 0) levelIdx--;
            logLedStatus();
            break;
        case '>': case '.':
            if (speedIdx < NSPEEDS - 1) speedIdx++;
            logLedStatus();
            break;
        case '<': case ',':
            if (speedIdx > 0) speedIdx--;
            logLedStatus();
            break;
        case 'z':
            blankFirst = !blankFirst;
            logf("blank-first %s\r\n", blankFirst ? "ON (black frame before each frame)" : "off");
            ledDirty = true;
            break;
        case 'x':
            ledRefresh = !ledRefresh;
            logLedStatus();
            break;
        case '[': tT0H -= tT0H > 100 ? 25 : 0; logTiming(); break;
        case ']': tT0H += tT0H < tBit - 200 ? 25 : 0; logTiming(); break;
        case '{': tT1H -= tT1H > tT0H + 50 ? 25 : 0; logTiming(); break;
        case '}': tT1H += tT1H < tBit - 100 ? 25 : 0; logTiming(); break;
        case '(': tBit -= tBit > tT1H + 150 ? 50 : 0; logTiming(); break;
        case ')': tBit += tBit < 3000 ? 50 : 0; logTiming(); break;
        case 'T':
            presetIdx = (presetIdx + 1) % (sizeof PRESETS / sizeof PRESETS[0]);
            tT0H = PRESETS[presetIdx].t0; tT1H = PRESETS[presetIdx].t1; tBit = PRESETS[presetIdx].bit;
            logf("preset: %s\r\n", PRESETS[presetIdx].name);
            logTiming();
            break;
        case 'd':
            ledDriverSelect((LedDriver)((ledDriver + 1) % 3));
            logLedStatus();
            break;
        case 'c': ledChase(); break;
        case 'b':
            setBoost(!boostOn);
            updateLedStatus();
            break;
        case '?': logLedStatus(); logTiming(); break;
        case 'h': printHelp(); break;
        default: break;
        }
    }
}

// ---------------------------------------------------------------- main
void setup()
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

    SPI.setMOSI(PA7);
    SPI.setMISO(PA6);
    SPI.setSCLK(PA5);
    oled.begin();
    oled.setContrast(160);

    readVoltages();
    snprintf(status, sizeof status, "Boost off, starting...");
    drawScreen();

    delay(1500); // time to open the serial monitor
    logf("\r\nTeensyRPN42 bring-up\r\n");
    logf("Clock: %s, SYSCLK %lu Hz\r\n", g_clockSrc == 1 ? "HSE 8 MHz" : "HSI FALLBACK (check Y3!)",
         SystemCoreClock);
    logf("Vbat %.2f V, Vbus %.2f V\r\n", vbat, vbus);

    strip.begin();
    strip.clear();
    ledDriverSelect(ledDriver);
    setBoost(true);
    ledChase();
    printHelp();
    logLedStatus();
}

void loop()
{
    static uint32_t tScan = 0, tLed = 0, tOled = 0;
    uint32_t now = millis();

    if (now - tScan >= 5) {
        tScan = now;
        if (scanKeys()) {
            tOled = 0; // redraw at once
            ledDirty = true;
        }
    }
    if (now - tLed >= 30) {
        tLed = now;
        ledUpdate();
    }
    if (now - tOled >= 200) {
        tOled = now;
        readVoltages();
        drawScreen();
    }
    handleSerial(Serial);
    handleSerial(uart2);
}
