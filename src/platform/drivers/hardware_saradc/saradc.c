#include "hardware/saradc.h"
#include "hardware/icu.h"
#include "platform/cpu.h"
#include "soc/saradc.h"

#include <stdbool.h>
#include <stddef.h>

#define CHANNEL_MAX     (12)
#define MODE_OFF        (0)
#define MODE_CONTINUOUS (3)

// The first sample after a start is not settled and is dropped.
#define SAMPLES (5)

// Limits of the polling loops, so a converter that does not answer cannot hang the caller.
#define SAMPLE_WAIT_POLLS (200000u)
#define DRAIN_MAX_READS   (1000u)

static volatile bool g_busy;

static void drain_fifo(void) {
    for (uint32_t n = 0; n < DRAIN_MAX_READS && !hw_saradc->config.fifo_empty; n++) {
        (void)hw_saradc->data;
        (void)hw_saradc->dat_after_sta;
    }
}

static int collect(uint16_t *raw) {
    uint32_t sum   = 0;
    unsigned count = 0;

    for (uint32_t polls = 0; polls < SAMPLE_WAIT_POLLS; polls++) {
        if (hw_saradc->config.fifo_empty) continue;

        const uint32_t sample = hw_saradc->dat_after_sta & 0xFFFF;
        if (count > 0) sum += sample;
        if (++count == SAMPLES) {
            *raw = (uint16_t)(sum / (SAMPLES - 1));
            return 0;
        }
    }
    return -ETIMEDOUT;
}

int saradc_read(const unsigned channel, uint16_t *raw) {
    if (channel > CHANNEL_MAX || raw == NULL) return -EINVAL;

    GLOBAL_INT_DECLARATION();
    GLOBAL_INT_DISABLE();
    const bool taken = g_busy;
    g_busy           = true;
    if (!taken) icu_saradc_power_up();
    GLOBAL_INT_RESTORE();
    if (taken) return -EBUSY;

    drain_fifo();
    hw_write_fields(hw_saradc->saturation_cfg,
        .sat_ctrl = 3,
        .sat_enable = 1,
    );
    hw_write_fields(hw_saradc->config,
        .mode = MODE_CONTINUOUS,
        .chnl_en = 1,
        .chnl = channel,
        .int_clr = 1,
        .pre_div = 0x10,
        .sample_rate = 0x20,
    );

    const int rc = collect(raw);

    hw_write_fields(hw_saradc->config,
        .mode = MODE_OFF,
        .int_clr = 1,
    );
    drain_fifo();

    GLOBAL_INT_DISABLE();
    icu_saradc_power_down();
    g_busy = false;
    GLOBAL_INT_RESTORE();
    return rc;
}
