#include "app/mic.h"

#include <FreeRTOS.h>
#include <task.h>

#include "hardware/audio.h"
#include "hardware/gdma.h"

// The DMA writes one 32-bit word per sample into a ring and interrupts after each chunk of 20 ms.
constexpr size_t CHUNK_SAMPLES = 160;
constexpr size_t CHUNKS        = 4;
constexpr size_t DMA_WORDS     = CHUNK_SAMPLES * CHUNKS;
constexpr size_t CHUNK_BYTES   = CHUNK_SAMPLES * sizeof(uint32_t);

// About half a second for the reader to fall behind. A power of two, so the free-running counters wrap cleanly.
constexpr uint32_t RING_SIZE = 4096;

namespace {

struct Mic {
    uint32_t dma[DMA_WORDS]; // first, so it has the alignment of the heap block
    uint8_t  ring[RING_SIZE];
    size_t   dma_read; // the next word of `dma` to encode
    int32_t  dc;       // the offset of the input, times 256
    uint32_t head;     // samples encoded so far
    uint32_t tail;     // samples handed out or lost so far
    int      channel;
};

Mic *volatile g_mic = nullptr;

uint8_t encode_ulaw(int32_t sample) {
    constexpr int32_t BIAS = 0x84;
    constexpr int32_t CLIP = 32635;

    const uint8_t sign = sample < 0 ? 0x80 : 0x00;
    if (sample < 0) sample = -sample;
    if (sample > CLIP) sample = CLIP;
    sample += BIAS;

    // The exponent is the place of the highest set bit, which is 7 to 14 now.
    unsigned exponent = 7;
    while (exponent > 0 && !(sample & (0x80 << exponent))) exponent--;
    const auto mantissa = static_cast<unsigned>(sample >> (exponent + 3)) & 0x0F;
    return static_cast<uint8_t>(~(sign | (exponent << 4) | mantissa));
}

// Runs in the DMA interrupt: encodes the whole chunks written since the last call.
void on_chunk(int) {
    Mic *mic = g_mic;
    if (!mic) return;

    const uint32_t written = gdma_dst_write_addr(mic->channel) - reinterpret_cast<uint32_t>(mic->dma);
    const size_t   end     = written / CHUNK_BYTES % CHUNKS * CHUNK_SAMPLES;

    while (mic->dma_read != end) {
        const int32_t sample = static_cast<int16_t>(mic->dma[mic->dma_read] & 0xFFFF);
        mic->dma_read        = (mic->dma_read + 1) % DMA_WORDS;

        // A high-pass filter of about 5 Hz.
        const int32_t level = sample - (mic->dc >> 8);
        mic->dc += level;

        mic->ring[mic->head % RING_SIZE] = encode_ulaw(level);
        mic->head                        = mic->head + 1;
    }
}

} // namespace

bool mic_start() {
    if (g_mic) return false;

    auto *mic = static_cast<Mic *>(pvPortMalloc(sizeof(Mic)));
    if (!mic) return false;
    mic->dma_read = 0;
    mic->dc       = 0;
    mic->head     = 0;
    mic->tail     = 0;

    mic->channel = gdma_reserve_channel();
    if (mic->channel < 0) {
        vPortFree(mic);
        return false;
    }

    const auto          buffer = reinterpret_cast<uint32_t>(mic->dma);
    const gdma_config_t config = {
        .src =
            {
                .mode          = GDMA_MODE_AUDIO,
                .addr          = audio_adc_fifo_addr(),
                .loop_addr     = 0,
                .loop_end_addr = 0,
                .incr          = false,
                .dw            = GDMA_DATA_WIDTH_32,
                .interval      = 0,
            },
        .dst =
            {
                .mode          = GDMA_MODE_DTCM,
                .addr          = buffer,
                .loop_addr     = buffer,
                .loop_end_addr = buffer + sizeof(mic->dma),
                .incr          = true,
                .dw            = GDMA_DATA_WIDTH_32,
                .interval      = 0,
            },
        .repeat   = true,
        .finish   = on_chunk,
        .h_finish = nullptr,
    };

    g_mic = mic; // the interrupt may come from here on
    if (gdma_configure(mic->channel, &config) != 0 || gdma_start(mic->channel, CHUNK_BYTES) != 0) {
        g_mic = nullptr;
        gdma_release_channel(mic->channel);
        vPortFree(mic);
        return false;
    }

    audio_adc_start();
    return true;
}

void mic_stop() {
    Mic *mic = g_mic;
    if (!mic) return;

    audio_adc_stop();
    gdma_stop(mic->channel);
    g_mic = nullptr;
    vTaskDelay(1); // a transfer under way still writes to the buffer
    gdma_release_channel(mic->channel);
    vPortFree(mic);
}

bool mic_read(uint8_t *out, const size_t count, uint32_t *position) {
    Mic *mic = g_mic;
    if (!mic) return false;

    // With the interrupt off, or it could overwrite the oldest samples while they are copied.
    taskENTER_CRITICAL();
    if (mic->head - mic->tail > RING_SIZE) mic->tail = mic->head - RING_SIZE;
    const bool enough = mic->head - mic->tail >= count;
    if (enough) {
        for (size_t i = 0; i < count; i++) out[i] = mic->ring[(mic->tail + i) % RING_SIZE];
        *position = mic->tail;
        mic->tail += count;
    }
    taskEXIT_CRITICAL();
    return enough;
}

void mic_discard() {
    Mic *mic = g_mic;
    if (!mic) return;

    taskENTER_CRITICAL();
    mic->tail = mic->head;
    taskEXIT_CRITICAL();
}
