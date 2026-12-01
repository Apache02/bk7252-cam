#ifndef _CAMERA_NOTIFY_H
#define _CAMERA_NOTIFY_H

#include <stdint.h>

// The capture interrupts wake the reader waiting for new data. One reader at a time: a second waiting reader
// is not woken and returns after its max_ms.

// Returns after notify_post(), after about max_ms, or, in a bare-metal build, on any interrupt. A post sent
// before the call may be missed, so the caller checks for data again after every return.
void notify_wait(uint32_t max_ms);

// IRQ context only, never a FIQ: under FreeRTOS a FIQ can interrupt the kernel while it edits its task lists.
// Does nothing when no reader waits.
void notify_post(void);

#endif // _CAMERA_NOTIFY_H
