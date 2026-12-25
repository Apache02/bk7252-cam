#include "hardware/audio.h"
#include "hardware/icu.h"
#include "hardware/sctrl.h"
#include "platform/cpu.h"
#include "soc/audio.h"
#include "soc/sctrl.h"

#include <stdbool.h>

// Gain of the stock camera firmware; the maximum is 124.
#define MIC_PGA (99)

// Values of the stock camera firmware for the audio part of the analog die. ctrl8 starts with both ADC channels
// powered down (bits 20 and 21).
#define ANALOG_CTRL8_VALUE  (0x0033187C)
#define ANALOG_CTRL9_VALUE  (0x82204607)
#define ANALOG_CTRL10_VALUE (0x808011A7)

// Another task may use the same SPI link to the analog die, and a write that comes before the previous one has
// retired is lost, so the write and its wait are one step.
static void analog_write(volatile uint32_t *reg, const uint32_t value) {
    GLOBAL_INT_DECLARATION();
    GLOBAL_INT_DISABLE();
    sctrl_analog_set(reg, value);
    GLOBAL_INT_RESTORE();
}

static void analog_adc_power(const bool on) {
    typeof(hw_sctrl->analog_ctrl8) reg = {.v = ANALOG_CTRL8_VALUE};
    reg.adc_l_pwd                      = !on;
    reg.adc_r_pwd                      = !on;
    analog_write(&hw_sctrl->analog_ctrl8.v, reg.v);
}

void audio_adc_start(void) {
    icu_audio_power_up();
    sctrl_audio_block_enable(true);

    // All blocks off, the ADC rate at 8 kHz.
    hw_audio->config.v = 0;
    for (unsigned i = 0; i < 3; i++) {
        hw_audio->dtmf_config[i] = 0;
        hw_audio->dac_config[i]  = 0;
    }

    hw_write_fields(hw_audio->adc_config0,
        .hpf2_coef_b2 = 0x3A22,
        .hpf2_bypass = 1,
        .digital_gain = 0x2D,
    );
    hw_audio->adc_config1 = 0x8BBF3A22;
    hw_audio->adc_config2 = 0xC9E6751C;
    hw_audio->fifo_config = 0x210;
    hw_audio->agc_config0 = 0x4A019465;
    hw_audio->agc_config1 = 0x02016C01;

    typeof(hw_audio->agc_config2) agc = {.v = 0x0F020940};
    agc.manual_pga                    = MIC_PGA;
    hw_audio->agc_config2.v           = agc.v;

    hw_audio->extend_config.manual_fracmod = 0;
    hw_audio->fifo_status                  = hw_audio->fifo_status;

    analog_write(&hw_sctrl->analog_ctrl9.v, ANALOG_CTRL9_VALUE);
    analog_write(&hw_sctrl->analog_ctrl10.v, ANALOG_CTRL10_VALUE);

    hw_write_fields(hw_audio->config,
        .adc_en = 1,
        .line_in_en = 1,
    );
    analog_adc_power(true);
}

void audio_adc_stop(void) {
    analog_adc_power(false);
    hw_audio->config.v = 0;
    sctrl_audio_block_enable(false);
    icu_audio_power_down();
}

uint32_t audio_adc_fifo_addr(void) { return (uint32_t)&hw_audio->adc_fifo; }
