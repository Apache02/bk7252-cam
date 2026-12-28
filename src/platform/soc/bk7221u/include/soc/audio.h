#pragma once

#include "platform/soc.h"


#define AUDIO_BASE_ADDR (0x00802B00)


typedef volatile struct {
    union {
        uint32_t v;
        struct {
            uint32_t adc_rate: 2;       // [1:0]  ADC sample rate: 0 = 8 kHz, 1 = 16 kHz, 2 = 44.1 kHz, 3 = 48 kHz
            uint32_t dac_en: 1;         // [2]
            uint32_t adc_en: 1;         // [3]
            uint32_t dtmf_en: 1;        // [4]
            uint32_t line_in_en: 1;     // [5]
            uint32_t dac_rate: 2;       // [7:6]  DAC sample rate, as adc_rate
            uint32_t reserved_8_31: 24; // [31:8]
        };
    } config;

    uint32_t dtmf_config[3]; // offsets 0x04..0x0C (NOT INVESTIGATED)

    union {
        uint32_t v;
        struct {
            uint32_t hpf2_coef_b2: 16; // [15:0]
            uint32_t hpf2_bypass: 1;   // [16]    1 = second high-pass filter bypassed
            uint32_t hpf1_bypass: 1;   // [17]    1 = first high-pass filter bypassed
            uint32_t digital_gain: 6;  // [23:18] 0x2D = 0 dB
            uint32_t reserved_24_31: 8; // [31:24]
        };
    } adc_config0; // offset 0x10

    uint32_t adc_config1;    // offset 0x14: high-pass filter coefficients
    uint32_t adc_config2;    // offset 0x18: high-pass filter coefficients
    uint32_t dac_config[3];  // offsets 0x1C..0x24 (NOT INVESTIGATED)
    uint32_t fifo_config;    // offset 0x28: FIFO thresholds and interrupt enables
    uint32_t agc_config0;    // offset 0x2C (NOT INVESTIGATED)
    uint32_t agc_config1;    // offset 0x30 (NOT INVESTIGATED)

    union {
        uint32_t v;
        struct {
            uint32_t reserved_0_18: 19; // [18:0]
            uint32_t agc_en: 1;         // [19]    1 = automatic gain control
            uint32_t manual_pga: 7;     // [26:20] microphone gain in manual mode, up to 124
            uint32_t manual_mode: 1;    // [27]    1 = manual_pga sets the gain
            uint32_t reserved_28_31: 4; // [31:28]
        };
    } agc_config2; // offset 0x34

    uint32_t fifo_status;    // offset 0x38: write back to clear
    uint32_t reserved_0x3c;  // offset 0x3C
    uint32_t reserved_0x40;  // offset 0x40
    uint32_t adc_fifo;       // offset 0x44: one sample pair per read, left [15:0], right [31:16]
    uint32_t reserved_0x48[6]; // offsets 0x48..0x5C

    union {
        uint32_t v;
        struct {
            uint32_t reserved_0: 1;     // [0]
            uint32_t manual_fracmod: 1; // [1]    1 = the ADC clock divider is set by hand instead of by adc_rate
            uint32_t reserved_2_31: 30; // [31:2]
        };
    } extend_config; // offset 0x60
} hw_audio_t;

static_assert(sizeof(hw_audio_t) == 25 * sizeof(uint32_t), "hw_audio_t size mismatch");

#define hw_audio ((volatile hw_audio_t *)AUDIO_BASE_ADDR)
