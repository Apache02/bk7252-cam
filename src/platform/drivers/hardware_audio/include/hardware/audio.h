#ifndef _HARDWARE_AUDIO_H
#define _HARDWARE_AUDIO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Powers the microphone path and samples it at 8 kHz. The caller reads the FIFO at audio_adc_fifo_addr(), usually with
// a GDMA channel in GDMA_MODE_AUDIO that is already armed. Not safe to call from two tasks at once.
void audio_adc_start(void);
void audio_adc_stop(void);

// A 32-bit read takes one sample pair: the left channel, signed 16-bit, in the low half.
uint32_t audio_adc_fifo_addr(void);

#ifdef __cplusplus
}
#endif

#endif // _HARDWARE_AUDIO_H
