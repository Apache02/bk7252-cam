#pragma once

#include "board.h"

// The power key is what wakes the chip again, so a board without one cannot be switched off.
#ifdef KEY_PWR_PIN

// Stops the camera and Wi-Fi and puts the chip into deep sleep until the power key is pressed; it then boots as after a
// reset. Takes some seconds. Returns only when it refuses, because a firmware update is running or it is
// already switching off.
void power_off();

// While true, no firmware update starts and no settings are stored.
bool power_off_active();

#else

inline bool power_off_active() { return false; }

#endif // KEY_PWR_PIN
