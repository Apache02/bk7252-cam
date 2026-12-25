#ifndef _RADIO_RF_CAL_H
#define _RADIO_RF_CAL_H

#include <stdint.h>

#define RF_CAL_CHANNELS 14u

// Factory radio calibration of this unit. Every gain is a row of the vendor's
// 32-row gain tables; the rate shift is added on top. Index 0 is channel 1.
typedef struct {
    uint8_t xtal;  // crystal load trim, 6 bits
    uint8_t lpf_i; // low-pass filter capacitor codes, 6 bits
    uint8_t lpf_q;
    uint8_t gain_b[RF_CAL_CHANNELS];
    uint8_t gain_g[RF_CAL_CHANNELS];
    uint8_t gain_n20[RF_CAL_CHANNELS];
    uint8_t gain_n40[RF_CAL_CHANNELS];
} rf_cal_t;

// The calibration read from flash at boot, or NULL when the sector is missing,
// incomplete or holds an out-of-range value.
const rf_cal_t *rf_cal_get(void);

#endif // _RADIO_RF_CAL_H
