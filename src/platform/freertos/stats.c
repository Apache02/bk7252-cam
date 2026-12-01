#include <stdint.h>
#include "hardware/time.h"
#include "platform/cpu.h"
#include <FreeRTOS.h>
#include <task.h>

// activate:
// configGENERATE_RUN_TIME_STATS = 1
// configUSE_STATS_FORMATTING_FUNCTIONS = 1

void intc_irq(void);
void intc_fiq(void);

#if (configGENERATE_RUN_TIME_STATS == 1)

// One unit is HF_TICKS_PER_UNIT ticks of the ~40 MHz counter, about 1 us. The 32-bit hardware counter wraps
// every ~107 s, so the deltas are summed here; the sums then wrap after ~71 min.
#define HF_HZ                (40000000u)
#define HF_TICKS_PER_UNIT    (HF_HZ / 1000000u)
#define HF_TICKS_PER_OS_TICK (HF_HZ / configTICK_RATE_HZ)

typedef struct {
    uint32_t previous;  // raw ticks at the last sample
    uint32_t remainder; // ticks not yet converted to a unit
    uint32_t units;
} channel_t;

// Raw ticks spent in the handlers, written only by them. A FIQ taken inside an IRQ counts as FIQ only.
static volatile uint32_t irq_ticks;
static volatile uint32_t fiq_ticks;

// The counter restarts when the Wi-Fi code resets the MAC block. Seen as a wrap, that would add ~107 s, so
// hf_total sums only the steps the OS tick allows.
static uint32_t   hf_last;
static TickType_t tick_last;
static uint32_t   hf_total;

static channel_t task_time;
static channel_t irq_time;
static channel_t fiq_time;

static void advance(channel_t *channel, const uint32_t raw) {
    channel->remainder += raw - channel->previous;
    channel->previous = raw;
    channel->units += channel->remainder / HF_TICKS_PER_UNIT;
    channel->remainder %= HF_TICKS_PER_UNIT;
}

// Task time is the counter minus the time in the handlers. Never called while a handler is being measured:
// the kernel samples from tasks, or from a handler's exit after its time is counted.
static void sample(void) {
    GLOBAL_INT_DECLARATION();
    GLOBAL_INT_DISABLE();
    const uint32_t   now   = get_hf_counter();
    const uint32_t   irq   = irq_ticks;
    const uint32_t   fiq   = fiq_ticks;
    const TickType_t ticks = xTaskGetTickCount();
    GLOBAL_INT_RESTORE();

    // A step twice as long as the OS ticks allow means the counter restarted; it has run `now` ticks since.
    const uint64_t limit = ((uint64_t)(TickType_t)(ticks - tick_last) + 1) * HF_TICKS_PER_OS_TICK * 2;
    uint32_t       step  = now - hf_last;
    if (step > limit) step = now <= limit ? now : 0;
    hf_last   = now;
    tick_last = ticks;
    hf_total += step;

    advance(&task_time, hf_total - irq - fiq);
    advance(&irq_time, irq);
    advance(&fiq_time, fiq);
}

void port_irq(void) {
    // IRQ mode masks only IRQ, so a FIQ can land here; its ticks are taken out of this handler's.
    GLOBAL_INT_DECLARATION();
    GLOBAL_INT_DISABLE();
    const uint32_t start      = get_hf_counter();
    const uint32_t fiq_before = fiq_ticks;
    GLOBAL_INT_RESTORE();

    intc_irq();

    GLOBAL_INT_DISABLE();
    irq_ticks += (get_hf_counter() - start) - (fiq_ticks - fiq_before);
    GLOBAL_INT_RESTORE();
}

void port_fiq(void) {
    const uint32_t start = get_hf_counter();
    intc_fiq();
    fiq_ticks += get_hf_counter() - start;
}

void vConfigureTimerForRunTimeStats() {
    hf_last   = get_hf_counter();
    tick_last = xTaskGetTickCount();
    hf_total  = 0;
    irq_ticks = 0;
    fiq_ticks = 0;
    task_time = (channel_t){0};
    irq_time  = (channel_t){0};
    fiq_time  = (channel_t){0};
}

uint32_t ulGetRunTimeCounterValue() {
    sample();
    return task_time.units;
}

void vGetInterruptRunTime(uint32_t *irq, uint32_t *fiq) {
    sample();
    *irq = irq_time.units;
    *fiq = fiq_time.units;
}

#else

void port_irq(void) { intc_irq(); }

void port_fiq(void) { intc_fiq(); }

void vConfigureTimerForRunTimeStats() {}

uint32_t ulGetRunTimeCounterValue() { return 0; }

void vGetInterruptRunTime(uint32_t *irq, uint32_t *fiq) {
    *irq = 0;
    *fiq = 0;
}

#endif
