#ifndef _HARDWARE_SARADC_H
#define _HARDWARE_SARADC_H

#include <stdint.h>
#include <errno.h> // used for error codes

#ifdef __cplusplus
extern "C" {
#endif

// Takes a few samples of one channel (0..12) and writes their average to *raw. The converter is powered only for
// the call. Polls for some milliseconds at most; not for interrupt handlers. Returns 0, -EINVAL (no such channel),
// -EBUSY (another task is reading) or -ETIMEDOUT (the converter gave no samples).
int saradc_read(unsigned channel, uint16_t *raw);

#ifdef __cplusplus
}
#endif

#endif // _HARDWARE_SARADC_H
