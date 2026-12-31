#include "rtc.h"

/* QEMU virt RISC-V exposes a Goldfish RTC at 0x101000.  The time register
 * is a 64-bit nanoseconds-since-epoch value at offset 0x00 (low 32) / 0x04
 * (high 32).  As a fallback we also support reading the time CSR. */
#define GOLDFISH_RTC 0x101000ULL
#define RTC_TIME_LOW  0x00
#define RTC_TIME_HIGH 0x04

static uint64_t boot_time;

static inline uint64_t rdtime(void) {
    uint64_t v;
    __asm__ volatile("rdtime %0" : "=r"(v));
    return v;
}

void rtc_init(void) {
    /* Best-effort: prefer Goldfish RTC epoch seconds when present. */
    uint32_t lo = *(volatile uint32_t *)(uintptr_t)(GOLDFISH_RTC + RTC_TIME_LOW);
    uint32_t hi = *(volatile uint32_t *)(uintptr_t)(GOLDFISH_RTC + RTC_TIME_HIGH);
    uint64_t nsec = ((uint64_t)hi << 32) | lo;
    if (nsec > 1000000000ULL) {
        boot_time = nsec / 1000000000ULL;
    } else {
        boot_time = 0;
    }
}

uint64_t rtc_gettime(void) {
    /* rdtime runs at timebase frequency (usually 10MHz on QEMU virt). */
    return rdtime() / 10000000ULL;
}

int rtc_available(void) { return 1; }

uint32_t rtc_read_wallclock(void) {
    if (boot_time) return (uint32_t)(boot_time + rtc_gettime());
    return (uint32_t)rtc_gettime();
}
