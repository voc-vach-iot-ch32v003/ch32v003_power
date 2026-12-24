/*
 * Test trên máy tính: so cách tách hẹn giờ 32 bit mới với công thức 64 bit cũ.
 * Chạy: test/host/run.sh (biên dịch với nhiều POWER_LSI_FREQUENCY_HZ khác nhau).
 */
#include <stdio.h>
#include <stdlib.h>
#include "../../src/ch32v003_power.c"

static int check(const uint32_t ms)
{
    const POWER_WakeupConfiguration_t cfg = {.pins = NULL, .pinCount = 0, .timeoutMs = ms};
    powerConfigureWakeup(&cfg);

    // Công thức cũ (uint64)
    const uint32_t maxTicks = POWER_AWU_MAX_TICKS;
    const uint64_t ticks = ((uint64_t)ms * POWER_LSI_FREQUENCY_HZ + 999) / 1000;
    const uint32_t expChunks = ms ? (uint32_t)(ticks / maxTicks) : 0;
    const uint32_t restTicks = ms ? (uint32_t)(ticks % maxTicks) : 0;
    const PowerAwuSetting_t expFull = powerCalculateAwu(maxTicks);
    PowerAwuSetting_t expRest = {0, 0xFF};
    if (restTicks) expRest = powerCalculateAwu(restTicks);

    if (wakeupState.fullChunks != expChunks || wakeupState.rest.window != expRest.window ||
        (restTicks && wakeupState.rest.prescalerCode != expRest.prescalerCode) ||
        (ms && (wakeupState.full.window != expFull.window || wakeupState.full.prescalerCode != expFull.prescalerCode)))
    {
        printf("SAI ms=%u: chunks %u/%u rest %u:%u / %u:%u\n", ms, wakeupState.fullChunks, expChunks,
               wakeupState.rest.prescalerCode, wakeupState.rest.window, expRest.prescalerCode, expRest.window);
        return 1;
    }
    return 0;
}

int main(void)
{
    static const uint32_t fixed[] = {0, 1, 7, 999, 1000, 1001, 30719, 30720, 30721, 61440, 60000, 3600000,
                                     86400000, UINT32_MAX - 1, UINT32_MAX};
    int fail = 0;
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) fail += check(fixed[i]);
    for (uint32_t ms = 0; ms < 200000; ms++) fail += check(ms);
    uint64_t x = 0x9E3779B97F4A7C15ULL;
    for (uint32_t i = 0; i < 5000000; i++)
    {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        fail += check((uint32_t)x);
        if (fail > 10) break;
    }
    printf("LSI=%lu: %s\n", (unsigned long)POWER_LSI_FREQUENCY_HZ, fail ? "SAI" : "khop");
    return fail != 0;
}
