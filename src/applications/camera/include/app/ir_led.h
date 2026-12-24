#pragma once

// The infrared LEDs, on FLASHLIGHT_PIN. While they are on, the camera task switches the sensor to monochrome.
// A board without the pin has none: they are never on.

// Turns them off. Call it once at boot.
void ir_led_init();

void ir_led_set(bool on);
bool ir_led_is_on();
