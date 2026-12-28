#pragma once

#include <stddef.h>
#include <stdint.h>

// The microphone as a source of G.711 u-law samples, 8 kHz mono. One user at a time. The hardware runs and the memory
// (about 7 KB) is taken only between mic_start() and mic_stop().

constexpr uint32_t MIC_SAMPLE_RATE = 8000;

// Returns false, leaving nothing on, when there is no memory or no DMA channel.
bool mic_start();
void mic_stop();

// Takes the oldest `count` samples, and in *position the number of samples recorded before them. The position jumps
// when a reader that fell behind has lost samples. Returns false when fewer than `count` samples are waiting.
bool mic_read(uint8_t *out, size_t count, uint32_t *position);

// Drops the samples that are waiting. Does nothing while the microphone is off.
void mic_discard();
