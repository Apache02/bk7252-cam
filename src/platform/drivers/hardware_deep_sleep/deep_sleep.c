#include "hardware/deep_sleep.h"
#include "hardware/icu.h"
#include "hardware/sctrl.h"
#include "hardware/wdt.h"
#include "platform/cpu.h"
#include "soc/flash.h"
#include "soc/sctrl.h"

#include <stdint.h>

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

// The order follows the vendor firmware, which also runs all of this from flash. Two differences: the CPU moves to the
// DCO first, by the frequency driver, which tunes it; and the analog control words are left alone, because the vendor
// writes them without waiting for the SPI link, so which of them take effect is not known. The value it has for
// analog_ctrl1 stops a CPU that runs from the DCO.
__dead2 void deep_sleep_enter(const gpio_num_t key) {
    GLOBAL_INT_DECLARATION();
    GLOBAL_INT_DISABLE();
    (void)__int_state; // never restored

    wdt_set(SEQUENCE_TIMEOUT_MS);
    wdt_up();

    hw_icu->peri_clk_pwd.v = PERI_CLK_PWD_ALL_BUT_WDT;
    hw_icu->irq_enable.v   = 0;

    clear_wake_sources();
    hw_sctrl->low_power_clk.lpo_clk_mux = LPO_SRC_ROSC;
    radio_power_down();

    // Nothing may run from the DPLL when the block enables below turn it off.
    sctrl_set_cpu_freq_hz(CPU_FREQ_180_MHZ);
    hw_sctrl->ctrl.flash_26m  = 0;
    hw_flash->config.clk_conf = FLASH_CLK_CONF_DCO;

    hw_write_fields(hw_sctrl->block_enable,
        .flash = 1,
        .rosc_32k = 1,
        .digital_core = 1,
        .analog_sys_ldo = 1,
        .write_key = SCTRL_BLOCK_ENABLE_WRITE_KEY,
    );
    hw_sctrl->rosc_cal.cal_en = 0;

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

    // Stopped last, or it could reset the chip out of its sleep.
    wdt_down();
    hw_sctrl->sleep.sleep_mode = SLEEP_MODE_DEEP;
    spin(SLEEP_WAIT_SPINS);

    // Still awake.
    wdt_reboot(1000);
}
