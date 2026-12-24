#include "ch32v003_power.h"
#include "ch32v003_gpio.h"

// Bit cao nhất của SWCFG[2:0] trong AFIO_PCFR1: 1 = tắt SWD (giống ch32v003_gpio)
#define POWER_AFIO_SWD_DISABLE (1UL << 26)

// PD1 = SWIO (mọi gói vỏ). Ô cấu hình 4 bit của PD1 trong GPIOD->CFGLR
#define POWER_SWIO_PIN 1U
#define POWER_SWIO_CONFIG_MASK (0xFUL << (POWER_SWIO_PIN * 4))

// Đường EXTI 9 nối sẵn với khối tự thức dậy (AWU) của PWR
#define POWER_EXTI_LINE_AWU (1UL << 9)

// Cửa sổ so sánh AWU 6 bit: chu kỳ = (AWUWR + 1) * hệ số chia / LSI
#define POWER_AWU_WINDOW_MAX 63U
#define POWER_AWU_PRESCALER_COUNT 14U
#define POWER_AWU_PRESCALER_MAX 61440UL

// Số nhịp LSI của một lần hẹn giờ dài nhất (64 * 61440 = 3932160, ~30.7s ở 128kHz)
#define POWER_AWU_MAX_TICKS ((POWER_AWU_WINDOW_MAX + 1UL) * POWER_AWU_PRESCALER_MAX)

#if POWER_ENABLE_TIMER
// Mã AWUPSC 0x2..0xF tương ứng hệ số chia 2, 4, ..., 4096, 10240, 61440
static const uint16_t awuPrescalers[POWER_AWU_PRESCALER_COUNT] = {
    2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 10240, POWER_AWU_PRESCALER_MAX
};
#endif

/**
 * @brief Một lần hẹn giờ AWU đã tính sẵn: mã hệ số chia + giá trị cửa sổ.
 */
typedef struct
{
    uint8_t prescalerCode;
    uint8_t window;
} PowerAwuSetting_t;

/**
 * @brief Trạng thái nguồn đánh thức (toàn chip chỉ có một khối PWR nên dùng một bản duy nhất).
 */
typedef struct
{
    uint8_t pinLines; // Mặt nạ đường EXTI 0-7 của các chân đánh thức
    uint32_t gpioClocks; // Clock các Port chứa chân đánh thức (giữ lại trong lúc ngủ)
    uint32_t fullChunks; // Số lần hẹn giờ dài nhất (~30s) phải chạy trước
    PowerAwuSetting_t full; // Cấu hình cho mỗi lần dài nhất
    PowerAwuSetting_t rest; // Cấu hình cho phần lẻ còn lại (window = 0xFF nếu không có)
} PowerWakeupState_t;

static PowerWakeupState_t wakeupState = {.rest = {0, 0xFF}};

// ============================================================================
// TÍNH THỜI GIAN HẸN GIỜ AWU (chạy lúc cấu hình, clock đầy đủ)
// ============================================================================

#if POWER_ENABLE_TIMER

// Chọn hệ số chia nhỏ nhất đủ chứa số nhịp LSI yêu cầu -> độ phân giải tốt nhất, không bao giờ ngủ thiếu
static PowerAwuSetting_t powerCalculateAwu(const uint32_t ticks)
{
    for (uint8_t i = 0; i < POWER_AWU_PRESCALER_COUNT; i++)
    {
        const uint32_t windowPlusOne = (ticks + awuPrescalers[i] - 1) / awuPrescalers[i];
        if (windowPlusOne <= POWER_AWU_WINDOW_MAX + 1)
        {
            const PowerAwuSetting_t setting = {(uint8_t)(i + 2), (uint8_t)(windowPlusOne ? windowPlusOne - 1 : 0)};
            return setting;
        }
    }
    const PowerAwuSetting_t longest = {POWER_AWU_PRESCALER_COUNT + 1, POWER_AWU_WINDOW_MAX};
    return longest;
}

/*
 * Tách ticks = ceil(timeoutMs * LSI / 1000) thành fullChunks lần dài nhất + restTicks, chỉ dùng phép tính 32 bit
 * (CH32V003 là RV32EC, không có lệnh chia: phép chia 64 bit kéo __udivdi3/__umoddi3 ~2.3KB flash).
 */
#if (POWER_LSI_FREQUENCY_HZ % 1000UL == 0) && (POWER_AWU_MAX_TICKS % (POWER_LSI_FREQUENCY_HZ / 1000UL) == 0)
// LSI là số nguyên nhịp/ms (mặc định 128kHz) và một lần dài nhất là số nguyên ms (30720ms): chia thẳng theo ms
#define POWER_LSI_TICKS_PER_MS (POWER_LSI_FREQUENCY_HZ / 1000UL)
#define POWER_AWU_MAX_MS (POWER_AWU_MAX_TICKS / POWER_LSI_TICKS_PER_MS)

static uint32_t powerSplitTicks(const uint32_t timeoutMs, uint32_t* restTicks)
{
    *restTicks = (timeoutMs % POWER_AWU_MAX_MS) * POWER_LSI_TICKS_PER_MS;
    return timeoutMs / POWER_AWU_MAX_MS;
}
#else
// LSI hiệu chỉnh lẻ (VD 112345Hz): timeoutMs = q * 1000 + r -> ticks = q * LSI + ceil(r * LSI / 1000).
// q * LSI có thể vượt 32 bit nên nhân dần từng bit của q, giữ thương/dư theo POWER_AWU_MAX_TICKS (chỉ cộng, dịch, so sánh)
_Static_assert(POWER_LSI_FREQUENCY_HZ < POWER_AWU_MAX_TICKS, "POWER_LSI_FREQUENCY_HZ phải nhỏ hơn 3932160");

static uint32_t powerSplitTicks(const uint32_t timeoutMs, uint32_t* restTicks)
{
    const uint32_t q = timeoutMs / 1000U;
    const uint32_t r = timeoutMs % 1000U;
    uint32_t chunks = 0;
    uint32_t rest = 0; // Luôn < POWER_AWU_MAX_TICKS
    for (int8_t bit = 31; bit >= 0; bit--)
    {
        chunks <<= 1;
        rest <<= 1;
        if (rest >= POWER_AWU_MAX_TICKS)
        {
            rest -= POWER_AWU_MAX_TICKS;
            chunks++;
        }
        if ((q >> bit) & 1U)
        {
            rest += POWER_LSI_FREQUENCY_HZ;
            if (rest >= POWER_AWU_MAX_TICKS)
            {
                rest -= POWER_AWU_MAX_TICKS;
                chunks++;
            }
        }
    }
    rest += (r * POWER_LSI_FREQUENCY_HZ + 999U) / 1000U; // <= LSI < POWER_AWU_MAX_TICKS
    if (rest >= POWER_AWU_MAX_TICKS)
    {
        rest -= POWER_AWU_MAX_TICKS;
        chunks++;
    }
    *restTicks = rest;
    return chunks;
}
#endif

static void powerPrepareTimer(const uint32_t timeoutMs)
{
    uint32_t restTicks;
    wakeupState.fullChunks = powerSplitTicks(timeoutMs, &restTicks);
    wakeupState.full = powerCalculateAwu(POWER_AWU_MAX_TICKS);
    wakeupState.rest.window = 0xFF;
    if (restTicks)
    {
        wakeupState.rest = powerCalculateAwu(restTicks);
    }

    RCC->APB1PCENR |= RCC_APB1Periph_PWR;
    RCC->RSTSCKR |= RCC_LSION;
    while (!(RCC->RSTSCKR & RCC_LSIRDY))
    {
    }
}

static uint8_t powerTimerEnabled(void)
{
    return wakeupState.fullChunks || wakeupState.rest.window != 0xFF;
}

#else

// POWER_ENABLE_TIMER = 0: bỏ hẳn phần hẹn giờ, timeoutMs bị bỏ qua (chỉ thức bằng chân)
#define powerTimerEnabled() 0

#endif // POWER_ENABLE_TIMER

// ============================================================================
// CẤU HÌNH NGUỒN ĐÁNH THỨC
// ============================================================================

void powerConfigureWakeup(const POWER_WakeupConfiguration_t* config)
{
    // 1. Xóa sạch cấu hình cũ (chỉ các đường EXTI thư viện từng dùng)
    const uint32_t oldLines = wakeupState.pinLines | POWER_EXTI_LINE_AWU;
    EXTI->EVENR &= ~oldLines;
    EXTI->INTENR &= ~oldLines;
    EXTI->FTENR &= ~oldLines;
    EXTI->RTENR &= ~oldLines;
    EXTI->INTFR = oldLines;
    PWR->AWUCSR &= ~PWR_AWUCSR_AWUEN;
    wakeupState.pinLines = 0;
    wakeupState.gpioClocks = 0;
    wakeupState.fullChunks = 0;
    wakeupState.rest.window = 0xFF;

    if (config == NULL) return;

    // 2. Chân đánh thức: Input kéo nội ngược chiều sườn, nối Port vào đường EXTI cùng số chân
    RCC->APB2PCENR |= RCC_APB2Periph_AFIO;
    for (uint8_t i = 0; i < config->pinCount; i++)
    {
        const uint8_t mcuPin = config->pins[i].mcuPin;
        if (!MCU_PIN_IS_GPIO(mcuPin)) continue;

        const uint8_t port = MCU_PIN_GET_PORT(mcuPin); // 0 = A, 1 = C, 2 = D
        const uint8_t line = MCU_PIN_GET_NUM(mcuPin);
        const uint32_t mask = 1UL << line;
        const POWER_WakeupTrigger_t trigger = config->pins[i].trigger;

        pinMode(mcuPin, trigger == POWER_WAKEUP_FALLING ? INPUT_PULLUP : INPUT_PULLDOWN);
        wakeupState.gpioClocks |= RCC_APB2Periph_GPIOA << (port ? port + 1 : 0);

        // EXTICR: 2 bit mỗi đường, mã Port A = 0, C = 2, D = 3
        AFIO->EXTICR = (AFIO->EXTICR & ~(0x3UL << (line * 2))) | ((uint32_t)(port ? port + 1 : 0) << (line * 2));

        if (trigger != POWER_WAKEUP_RISING) EXTI->FTENR |= mask;
        if (trigger != POWER_WAKEUP_FALLING) EXTI->RTENR |= mask;
        EXTI->EVENR |= mask; // Sự kiện đánh thức WFE
        EXTI->INTENR |= mask; // Chỉ để có cờ INTFR phân biệt chân với hẹn giờ (thư viện không bật NVIC)
        wakeupState.pinLines |= mask;
    }

#if POWER_ENABLE_TIMER
    // 3. Hẹn giờ: tính sẵn cấu hình AWU, bật LSI
    if (config->timeoutMs)
    {
        powerPrepareTimer(config->timeoutMs);
    }
#endif
}

// ============================================================================
// VÀO / RA CHẾ ĐỘ NGỦ
// ============================================================================

#if POWER_ENABLE_TIMER
// Chờ một lần hẹn giờ AWU. Trả về 1 nếu bị chân đánh thức cắt ngang
static uint8_t powerWaitTimer(const PowerAwuSetting_t setting)
{
    PWR->AWUCSR &= ~PWR_AWUCSR_AWUEN; // Tắt rồi bật lại để bộ đếm AWU bắt đầu từ 0
    PWR->AWUPSC = (PWR->AWUPSC & ~0xFUL) | setting.prescalerCode;
    PWR->AWUWR = (PWR->AWUWR & ~0x3FUL) | setting.window;
    EXTI->EVENR |= POWER_EXTI_LINE_AWU;
    EXTI->FTENR |= POWER_EXTI_LINE_AWU;
    EXTI->INTFR = POWER_EXTI_LINE_AWU;
    PWR->AWUCSR |= PWR_AWUCSR_AWUEN;

    __WFE();
    return (EXTI->INTFR & wakeupState.pinLines) != 0;
}
#endif

static void powerWaitForWakeup(void)
{
    if (!powerTimerEnabled())
    {
        // Chỉ có chân: bỏ qua các lần thức không do chân (sự kiện lạ) và ngủ tiếp
        do
        {
            __WFE();
        } while (!(EXTI->INTFR & wakeupState.pinLines));
        return;
    }

#if POWER_ENABLE_TIMER
    uint8_t interrupted = 0;
    for (uint32_t i = 0; i < wakeupState.fullChunks && !interrupted; i++)
    {
        interrupted = powerWaitTimer(wakeupState.full);
    }
    if (!interrupted && wakeupState.rest.window != 0xFF)
    {
        powerWaitTimer(wakeupState.rest);
    }

    PWR->AWUCSR &= ~PWR_AWUCSR_AWUEN;
    EXTI->EVENR &= ~POWER_EXTI_LINE_AWU;
    EXTI->FTENR &= ~POWER_EXTI_LINE_AWU;
#endif
}

#if POWER_SLEEP_DISABLE_SWD
/**
 * @brief PD1 đang là chân SWIO và an toàn để kéo lên trong lúc ngủ?
 * @details Tắt SWD biến PD1 thành GPIO; không cắm mạch nạp thì chân thả nổi, nhiễu làm chip thức liên tục
 *          (đo trên J4M6 Standby: xung mỗi ~15ms, trung bình 11.5µA thay vì 9.95µA). Bỏ qua nếu người dùng đã
 *          dùng PD1 làm GPIO, hoặc (J4M6) đang lái PD4/PD5 làm output trên cùng chân 8.
 */
static uint8_t powerSwioNeedsPullUp(const uint32_t swdDisabled)
{
    if (swdDisabled) return 0;
#if defined(CH32V003_J4M6)
    // 2 bit MODE khác 0 = output
    if (GPIOD->CFGLR & ((0x3UL << (4 * 4)) | (0x3UL << (5 * 4)))) return 0;
#endif
    return 1;
}
#endif

static uint8_t powerEnterLowPower(const uint8_t deep)
{
    if (!wakeupState.pinLines && !powerTimerEnabled()) return 0;

    // 1. Lưu trạng thái cần khôi phục
    const uint32_t apb1Clocks = RCC->APB1PCENR;
    const uint32_t apb2Clocks = RCC->APB2PCENR;
    const uint32_t clockConfig = RCC->CFGR0;
    const uint32_t pllOn = RCC->CTLR & RCC_PLLON;
    const uint32_t sysTickControl = SysTick->CTLR;
    RCC->APB2PCENR |= RCC_APB2Periph_AFIO;
    const uint32_t swdDisabled = AFIO->PCFR1 & POWER_AFIO_SWD_DISABLE;

#if POWER_SLEEP_DISABLE_SWD
    // SWD tắt trong lúc ngủ: kéo PD1 lên bằng Pull-up nội để chân SWIO bỏ trống không làm chip thức liên tục
    RCC->APB2PCENR |= RCC_APB2Periph_GPIOD;
    const uint8_t swioPullUp = powerSwioNeedsPullUp(swdDisabled);
    const uint32_t swioConfig = GPIOD->CFGLR & POWER_SWIO_CONFIG_MASK;
    const uint32_t swioOutput = GPIOD->OUTDR & (1UL << POWER_SWIO_PIN);
    AFIO->PCFR1 |= POWER_AFIO_SWD_DISABLE;
    if (swioPullUp)
    {
        GPIOD->CFGLR = (GPIOD->CFGLR & ~POWER_SWIO_CONFIG_MASK) | (0x8UL << (POWER_SWIO_PIN * 4)); // Input kéo lên/xuống
        GPIOD->BSHR = 1UL << POWER_SWIO_PIN; // Chọn kéo lên
    }
#endif

    // 2. Dừng SysTick (ngắt 1ms của ch32v003_timer sẽ đánh thức CPU liên tục), chỉ giữ clock cần cho việc thức
    SysTick->CTLR &= ~1UL;
    RCC->APB1PCENR = RCC_APB1Periph_PWR;
    RCC->APB2PCENR = wakeupState.gpioClocks | RCC_APB2Periph_AFIO;

    if (deep)
    {
        PWR->CTLR |= PWR_CTLR_PDDS;
        PFIC->SCTLR |= (1 << 2); // SLEEPDEEP
    }
    else
    {
        // Sleep: chạy HSI / 256 (~94kHz), tắt PLL
        RCC->CFGR0 = (RCC->CFGR0 & ~RCC_SW) | RCC_SW_HSI;
        while ((RCC->CFGR0 & RCC_SWS) != RCC_SWS_HSI)
        {
        }
        RCC->CTLR &= ~RCC_PLLON;
        RCC->CFGR0 |= RCC_HPRE;
        PWR->CTLR &= ~PWR_CTLR_PDDS;
        PFIC->SCTLR &= ~(1 << 2);
    }

    // 3. Ngủ tới khi có nguồn đánh thức
    EXTI->INTFR = wakeupState.pinLines | POWER_EXTI_LINE_AWU;
    powerWaitForWakeup();
    EXTI->INTFR = wakeupState.pinLines | POWER_EXTI_LINE_AWU;

    // 4. Khôi phục: bỏ deep sleep, bật lại PLL nếu trước đó có dùng, rồi trả nguyên cấu hình clock
    PFIC->SCTLR &= ~(1 << 2);
    PWR->CTLR &= ~PWR_CTLR_PDDS;
    RCC->CFGR0 = (RCC->CFGR0 & ~RCC_HPRE) | (clockConfig & RCC_HPRE);
    if (pllOn)
    {
        RCC->CTLR |= RCC_PLLON;
        while (!(RCC->CTLR & RCC_PLLRDY))
        {
        }
    }
    RCC->CFGR0 = clockConfig;
    while ((RCC->CFGR0 & RCC_SWS) != ((clockConfig & RCC_SW) << 2))
    {
    }

    RCC->APB1PCENR = apb1Clocks;
    RCC->APB2PCENR = apb2Clocks | RCC_APB2Periph_AFIO | RCC_APB2Periph_GPIOD;
#if POWER_SLEEP_DISABLE_SWD
    if (swioPullUp)
    {
        GPIOD->CFGLR = (GPIOD->CFGLR & ~POWER_SWIO_CONFIG_MASK) | swioConfig;
        GPIOD->OUTDR = (GPIOD->OUTDR & ~(1UL << POWER_SWIO_PIN)) | swioOutput;
    }
#endif
    AFIO->PCFR1 = (AFIO->PCFR1 & ~POWER_AFIO_SWD_DISABLE) | swdDisabled;
    RCC->APB2PCENR = apb2Clocks;
    SysTick->CTLR = sysTickControl;
    return 1;
}

uint8_t powerSleep(void)
{
    return powerEnterLowPower(0);
}

uint8_t powerStandby(void)
{
    return powerEnterLowPower(1);
}
