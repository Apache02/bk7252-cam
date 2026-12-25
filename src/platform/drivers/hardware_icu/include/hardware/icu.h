#pragma once

#include "platform/cpu.h"
#include "soc/icu.h"


typedef enum { PERI_CLK_DCO = 0, PERI_CLK_26M_XTAL = 1 } peri_clk_t;

typedef enum {
    QSPI_CLK_MUX_DCO  = 0,
    QSPI_CLK_MUX_26M  = 1,
    QSPI_CLK_MUX_120M = 2,
} qspi_clk_t;

typedef enum {
    DCO_DIVIDER_1 = 0,
    DCO_DIVIDER_2,
    DCO_DIVIDER_4,
    DCO_DIVIDER_8,
} dco_divider_t;

typedef enum {
    PWM_CLK_PCLK = 0,
    PWM_CLK_LPO  = 1,
} pwm_clk_t;

typedef enum {
    CLK26M_DIVIDER_1 = 0,
    CLK26M_DIVIDER_2,
    CLK26M_DIVIDER_4,
    CLK26M_DIVIDER_8,
} clk26m_div_t;

typedef enum {
    JTAG_SEL_WR_ARM = 0x7111E968,
    JTAG_SEL_WR_TL4 = 0x7111E410,
    JTAG_SEL_RD_ARM = 0x00000000,
    JTAG_SEL_RD_TL4 = 0x00000001,
} jtag_select_t;


#ifdef __cplusplus
extern "C" {
#endif

static inline void icu_uart1_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.uart1 = clk; }

static inline void icu_uart2_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.uart2 = clk; }

static inline void icu_i2c1_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.i2c1 = clk; }

static inline void icu_i2c2_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.i2c2 = clk; }

static inline void icu_irda_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.irda = clk; }

static inline void icu_saradc_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.saradc = clk; }

static inline void icu_saradc_aud_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.saradc_aud = clk; }

static inline void icu_spi_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.spi = clk; }

static inline void icu_pwms_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.pwms = clk; }

static inline void icu_sdio_clk(peri_clk_t clk) { hw_icu->peri_clk_mux.sdio = clk; }

static inline void icu_qspi_clk(qspi_clk_t clk) { hw_icu->peri_clk_mux.qspi = clk; }

static inline void icu_dco_divider(dco_divider_t divider) { hw_icu->peri_clk_mux.dco_clk_div = divider; }

// Every peripheral has its bit in this one register, and tasks and interrupts change theirs independently. The update
// is masked, or one could undo another. `value` is evaluated inside the masked section.
#define ICU_PERI_CLK_PWD_SET(field, value)    \
    do {                                      \
        GLOBAL_INT_DECLARATION();             \
        GLOBAL_INT_DISABLE();                 \
        hw_icu->peri_clk_pwd.field = (value); \
        GLOBAL_INT_RESTORE();                 \
    } while (0)

static inline void icu_uart1_power_up() { ICU_PERI_CLK_PWD_SET(uart1, 0); }

static inline void icu_uart1_power_down() { ICU_PERI_CLK_PWD_SET(uart1, 1); }

static inline void icu_uart2_power_up() { ICU_PERI_CLK_PWD_SET(uart2, 0); }

static inline void icu_uart2_power_down() { ICU_PERI_CLK_PWD_SET(uart2, 1); }

static inline void icu_i2c1_power_up() { ICU_PERI_CLK_PWD_SET(i2c1, 0); }

static inline void icu_i2c1_power_down() { ICU_PERI_CLK_PWD_SET(i2c1, 1); }

static inline void icu_i2c2_power_up() { ICU_PERI_CLK_PWD_SET(i2c2, 0); }

static inline void icu_i2c2_power_down() { ICU_PERI_CLK_PWD_SET(i2c2, 1); }

static inline void icu_jpeg_power_up() { ICU_PERI_CLK_PWD_SET(jpeg_encoder, 0); }

static inline void icu_jpeg_power_down() { ICU_PERI_CLK_PWD_SET(jpeg_encoder, 1); }

static inline void icu_saradc_power_up() { ICU_PERI_CLK_PWD_SET(saradc, 0); }

static inline void icu_saradc_power_down() { ICU_PERI_CLK_PWD_SET(saradc, 1); }

static inline void icu_audio_power_up() { ICU_PERI_CLK_PWD_SET(audio, 0); }

static inline void icu_audio_power_down() { ICU_PERI_CLK_PWD_SET(audio, 1); }

#ifdef __cplusplus
}
#endif
