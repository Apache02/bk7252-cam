#include "app/battery.h"

#include <stdint.h>

#include "board.h"

#ifdef BATTERY_ADC_CHANNEL

#include "hardware/saradc.h"

// Typical readings of the converter at 200 mV and at 2000 mV.
constexpr int RAW_AT_200_MV  = 335;
constexpr int RAW_AT_2000_MV = 3480;

static volatile int g_last_mv = -1;

int battery_read_mv() {
    uint16_t  raw;
    const int error = saradc_read(BATTERY_ADC_CHANNEL, &raw);
    if (error == -EBUSY) return g_last_mv; // another request is reading it now
    if (error != 0) return -1;

    const int adc_mv = 200 + (raw - RAW_AT_200_MV) * (2000 - 200) / (RAW_AT_2000_MV - RAW_AT_200_MV);
    // The channel sees half of the battery voltage. Below 200 mV the line can go under zero.
    const int mv = adc_mv > 0 ? adc_mv * 2 : 0;
    g_last_mv    = mv;
    return mv;
}

#else

int battery_read_mv() { return -1; }

#endif // BATTERY_ADC_CHANNEL
