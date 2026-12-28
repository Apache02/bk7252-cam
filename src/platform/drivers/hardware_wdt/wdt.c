#include "hardware/wdt.h"
#include "hardware/icu.h"
#include "soc/wdt.h"
#include <stdbool.h>
#include "board.h"

#ifdef BOARD_OUTPUT_LOW_PINS
#include "hardware/gpio.h"
#include "platform/cpu.h"
#endif

// Every reload writes the period too, so it has to be supplied each time. ctrl reads the
// period back, so no copy is kept.
static void wdt_reload(uint16_t period) {
    hw_write_fields(hw_wdt->ctrl,
        .period = period,
        .key = WDT_KEY_1ST,
    );
    hw_write_fields(hw_wdt->ctrl,
        .period = period,
        .key = WDT_KEY_2ND,
    );
}

void wdt_ping(void) { wdt_reload(hw_wdt->ctrl.period); }

void wdt_set(uint16_t period) { wdt_reload(period); }

void wdt_up(void) { hw_icu->peri_clk_pwd.arm_wdt = 0; }

void wdt_down(void) { hw_icu->peri_clk_pwd.arm_wdt = 1; }

int wdt_is_active(void) { return hw_icu->peri_clk_pwd.arm_wdt == 0; }

__dead2 void wdt_reboot(uint16_t delay) {
#ifdef BOARD_OUTPUT_LOW_PINS
    // Motor coils, amplifier and LEDs must not stay on until the reset. Interrupts stay off, so no task turns one
    // on again.
    portDisableInt();
    static const gpio_num_t low_pins[] = BOARD_OUTPUT_LOW_PINS;
    // The configuration write also clears the output level.
    for (unsigned i = 0; i < sizeof(low_pins) / sizeof(low_pins[0]); i++) gpio_config(low_pins[i], GPIO_OUT);
#endif
    wdt_set(delay);
    wdt_up();
    while (true);
}
