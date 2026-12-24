#pragma once

// The battery voltage in mV, or -1 when it cannot be read or the board has no way to. Uses the chip's typical ADC
// calibration, so expect an error of some percent. With USB plugged in it may show the charger instead of the cell.
// A call during the read of another one returns the previous value.
int battery_read_mv();
