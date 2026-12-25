#pragma once

// Starts the task that reads the two keys.
//
// Power key: two short presses in a row reboot the board. Holding it for 3 seconds and letting go switches the board
// off; the LED stays on from the 3rd second. The next press switches it on.
// Mode key: a short press toggles the access point until the next reboot; holding it for 10 seconds
// resets the settings. The LED stays on from the 2nd second of the hold as a warning.
void keys_start();
