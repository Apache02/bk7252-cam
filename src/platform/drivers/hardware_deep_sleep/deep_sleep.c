#include "hardware/deep_sleep.h"
#include "hardware/icu.h"
#include "hardware/sctrl.h"
#include "hardware/wdt.h"
#include "platform/cpu.h"
#include "soc/flash.h"
#include "soc/jpeg.h"
#include "soc/sctrl.h"

#include <stdint.h>
#include <stdio.h>

// Every peripheral clock below the 26 MHz timer except the watchdog (bit 8), which guards the sequence.
#define PERI_CLK_PWD_ALL_BUT_WDT (0x000FFEFF)

// Far longer than the sequence takes, also if a clock change alters the rate of the watchdog.
#define SEQUENCE_TIMEOUT_MS (10000)

// The flash clock from the DCO, as the vendor firmware sets it before sleep.
#define FLASH_CLK_CONF_DCO (9)

#define WAKE_EDGE_FALLING (1u)
#define WAKE_EDGE_RISING  (0u)

// Long enough for the pull-up, and for the sleep command to act.
#define PULLUP_SETTLE_SPINS (10000u)
#define SLEEP_WAIT_SPINS    (20000000u)

// Kept in sw_retention, which survives a sleep but not a watchdog or power-on reset.
#define RETENTION_SLEEP_MARK (0x51EE)

// Kept in the end of the JPEG quantization table, which survives a watchdog reset. A camera start overwrites it.
#define TRACE_MAGIC (0x5EE90000)
#define TRACE_STEP  (hw_jpeg->quantization_table[31])
#define TRACE_GPIO  (hw_jpeg->quantization_table[30])
#define TRACE_USB   (hw_jpeg->quantization_table[29])
#define TRACE_SLEEP (hw_jpeg->quantization_table[28])

enum {
    STEP_STARTED = 1,
    STEP_CLOCKS_ON_DCO,
    STEP_ANALOG_SET,
    STEP_BLOCKS_OFF,
    STEP_SLEEP_COMMAND, // given, and the CPU did not get to the next step
    STEP_STILL_AWAKE,   // the command had no effect
};

static void trace_step(const uint32_t step) { TRACE_STEP = TRACE_MAGIC | step; }

static void spin(const uint32_t count) {
    for (volatile uint32_t n = 0; n < count; n++) {
    }
}

static void clear_wake_sources(void) {
    hw_sctrl->gpio_wakeup_en          = 0;
    hw_sctrl->gpio_wakeup_int_status  = 0xFFFFFFFF;
    hw_sctrl->gpio_wakeup_en1         = 0;
    hw_sctrl->gpio_wakeup_int_status1 = 0xFF;
    hw_sctrl->block_en_mux            = 0;

    hw_sctrl->rosc_timer.int_status = 1;
    hw_sctrl->rosc_timer.enable     = 0;
}

static void radio_power_down(void) {
    // One half at a time, each block before its clocks, as the vendor firmware does.
    hw_write_fields(hw_sctrl->power_mac_modem,
        .mac_pwd = MAC_PWD,
    );
    hw_sctrl->modem_core_reset_phy_hclk.mac_hclk_enable = 0;
    hw_sctrl->ctrl.mac_clk480m_pwd                      = 1;
    hw_write_fields(hw_sctrl->power_mac_modem,
        .modem_pwd = MODEM_PWD,
    );
    hw_sctrl->modem_core_reset_phy_hclk.phy_hclk_enable = 0;
    hw_sctrl->ctrl.modem_clk480m_pwd                    = 1;
}

// The vendor's values for sleep. Words 2, 3, 5 and 6 are the power-on defaults, word 4 differs from its default in one
// bit. The vendor also writes 0x7819A59B to analog_ctrl1; that is left out, because its divider setting stops a CPU
// that runs from the DCO.
static void analog_set_for_sleep(void) {
    sctrl_analog_set(&hw_sctrl->analog_ctrl0, 0x7819A59B);
    sctrl_analog_set(&hw_sctrl->analog_ctrl2, 0x84036080);
    sctrl_analog_set(&hw_sctrl->analog_ctrl3, 0x180004A0);
    sctrl_analog_set(&hw_sctrl->analog_ctrl4, 0x84200E52);
    sctrl_analog_set(&hw_sctrl->analog_ctrl5, 0x3B13B13B);
    sctrl_analog_set(&hw_sctrl->analog_ctrl6.v, 0x00B09350);
    sctrl_analog_set(&hw_sctrl->analog_ctrl7, 0x0441A7F0);
    sctrl_analog_set(&hw_sctrl->analog_ctrl8.v, 0x003B187C);
    sctrl_analog_set(&hw_sctrl->analog_ctrl9.v, 0x82204007);
    sctrl_analog_set(&hw_sctrl->analog_ctrl10.v, 0x80801432);
}

void deep_sleep_print_start_cause(void) {
    const uint32_t retention = hw_sctrl->sw_retention.v;
    const uint32_t trace     = TRACE_STEP;
    const uint32_t step      = (trace & 0xFFFF0000) == TRACE_MAGIC ? trace & 0xFFFF : 0;

    const char *cause = "no power off before this start, or power was lost";
    if (retention == RETENTION_SLEEP_MARK) {
        cause = "woke from deep sleep";
    } else if (step != 0) {
        cause = "reset during power off";
    }
    printf("[power] start: %s\r\n", cause);
    printf("[power] wake gpio=%08lx gpio1=%02lx usb=%lx rtc=%08lx retention=%04lx step=%lu\r\n",
           (unsigned long)hw_sctrl->gpio_wakeup_int_status, (unsigned long)hw_sctrl->gpio_wakeup_int_status1,
           (unsigned long)hw_sctrl->usb_plug_wakeup.v, (unsigned long)hw_sctrl->rosc_timer.v, (unsigned long)retention,
           (unsigned long)step);
    if (step == STEP_STILL_AWAKE) {
        printf("[power] sleep command ignored: gpio=%08lx usb=%lx sleep=%08lx\r\n", (unsigned long)TRACE_GPIO,
               (unsigned long)TRACE_USB, (unsigned long)TRACE_SLEEP);
    }
    TRACE_STEP = 0;
}

// The order follows the vendor firmware, which also runs all of this from flash. One difference: the CPU moves to the
// DCO first, by the frequency driver, which tunes it, and the analog control words follow.
__dead2 void deep_sleep_enter(const gpio_num_t key) {
    GLOBAL_INT_DECLARATION();
    GLOBAL_INT_DISABLE();
    (void)__int_state; // never restored

    wdt_set(SEQUENCE_TIMEOUT_MS);
    wdt_up();
    trace_step(STEP_STARTED);

    hw_icu->peri_clk_pwd.v = PERI_CLK_PWD_ALL_BUT_WDT;
    hw_icu->irq_enable.v   = 0;

    clear_wake_sources();
    hw_sctrl->low_power_clk.lpo_clk_mux = LPO_SRC_ROSC;
    radio_power_down();

    // Nothing may run from the DPLL when the block enables below turn it off.
    sctrl_set_cpu_freq_hz(CPU_FREQ_180_MHZ);
    hw_sctrl->ctrl.flash_26m  = 0;
    hw_flash->config.clk_conf = FLASH_CLK_CONF_DCO;
    trace_step(STEP_CLOCKS_ON_DCO);

    analog_set_for_sleep();
    trace_step(STEP_ANALOG_SET);

    hw_write_fields(hw_sctrl->block_enable,
        .flash = 1,
        .rosc_32k = 1,
        .digital_core = 1,
        .analog_sys_ldo = 1,
        .write_key = SCTRL_BLOCK_ENABLE_WRITE_KEY,
    );
    hw_sctrl->rosc_cal.cal_en = 0;
    trace_step(STEP_BLOCKS_OFF);

    for (gpio_num_t pin = 0; pin <= GPIO_NUM_MAX; pin++) gpio_config(pin, GPIO_HIGH_IMPEDANCE);
    gpio_config(key, GPIO_IN_PULLUP);
    spin(PULLUP_SETTLE_SPINS);

    // A key that is held now can only be released.
    const uint32_t edge              = gpio_get(key) ? WAKE_EDGE_FALLING : WAKE_EDGE_RISING;
    hw_sctrl->gpio_wakeup_int_status = 0xFFFFFFFF;
    hw_sctrl->gpio_wakeup_type       = edge << key;
    hw_sctrl->gpio_wakeup_en         = 1u << key;

    hw_sctrl->gpio_wakeup_int_status1 = 0xFF;
    hw_sctrl->gpio_wakeup_type1       = 0;
    hw_sctrl->gpio_wakeup_en1         = 0;

    // Clears a pending plug event and leaves the USB wake-up off.
    hw_write_fields(hw_sctrl->usb_plug_wakeup,
        .plug_in_int = 1,
        .plug_out_int = 1,
    );

    hw_sctrl->sw_retention.v = RETENTION_SLEEP_MARK;
    trace_step(STEP_SLEEP_COMMAND);

    // Stopped last, or it could reset the chip out of its sleep.
    wdt_down();
    hw_sctrl->sleep.sleep_mode = SLEEP_MODE_DEEP;
    spin(SLEEP_WAIT_SPINS);

    // Still awake.
    TRACE_GPIO  = hw_sctrl->gpio_wakeup_int_status;
    TRACE_USB   = hw_sctrl->usb_plug_wakeup.v;
    TRACE_SLEEP = hw_sctrl->sleep.v;
    trace_step(STEP_STILL_AWAKE);
    wdt_reboot(1000);
}
