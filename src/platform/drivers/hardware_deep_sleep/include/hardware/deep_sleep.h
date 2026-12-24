#ifndef _HARDWARE_DEEP_SLEEP_H
#define _HARDWARE_DEEP_SLEEP_H

#include <sys/cdefs.h>
#include "hardware/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

// Puts the chip into deep sleep until `key`, a GPIO 0..31 with a button to ground, changes level: a press when the key
// is up now. The chip then starts from the bootloader, as after a reset. RAM is lost and every other GPIO floats, so
// the caller finishes flash writes and output first. The watchdog runs until the
// sleep command and resets the chip if a step before it hangs. If the command has no effect, the chip is reset too.
__dead2 void deep_sleep_enter(gpio_num_t key);

// Prints why the chip started: a wake from deep sleep with its source, or a reset and the step of deep_sleep_enter() it
// came at. Call before sctrl_init(), which overwrites the retention register, and before the camera starts.
void deep_sleep_print_start_cause(void);

#ifdef __cplusplus
}
#endif

#endif // _HARDWARE_DEEP_SLEEP_H
