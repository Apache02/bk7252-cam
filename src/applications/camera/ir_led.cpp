#include "app/ir_led.h"

#include "board.h"

#ifdef FLASHLIGHT_PIN

#include "hardware/gpio.h"

static volatile bool s_on = false;

void ir_led_init() {
    gpio_config(FLASHLIGHT_PIN, GPIO_OUT);
    ir_led_set(false);
}

void ir_led_set(const bool on) {
    s_on = on;
    gpio_put(FLASHLIGHT_PIN, on != (FLASHLIGHT_PIN_INVERTED != 0));
}

bool ir_led_is_on() { return s_on; }

#else

void ir_led_init() {}

void ir_led_set(bool) {}

bool ir_led_is_on() { return false; }

#endif // FLASHLIGHT_PIN
