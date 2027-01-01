/* See include/flowbot/recording.h. */
#include "flowbot/recording.h"

#include <math.h>
#include <string.h>

#define SAMPLE_BYTES 2

size_t fb_recording_bytes(uint32_t seconds) {
    return FB_RECORDING_HEADER + (size_t)seconds * FB_RECORDING_RATE * SAMPLE_BYTES;
}

void fb_recording_begin(fb_recording_t *recording, void *memory, uint32_t seconds) {
    recording->wav = memory;
    recording->limit = (size_t)seconds * FB_RECORDING_RATE;
    recording->samples = 0;
}

int16_t *fb_recording_room(fb_recording_t *recording, size_t *samples) {
    *samples = recording->limit - recording->samples;
    return (int16_t *)(void *)(recording->wav + FB_RECORDING_HEADER) + recording->samples;
}

void fb_recording_add(fb_recording_t *recording, size_t samples) {
    size_t room = recording->limit - recording->samples;
    recording->samples += samples < room ? samples : room;
}

void fb_recording_shorten(fb_recording_t *recording, uint32_t seconds) {
    size_t limit = (size_t)seconds * FB_RECORDING_RATE;
    if (limit >= recording->limit) return;
    recording->limit = limit;
    if (recording->samples <= limit) return;
    memset(recording->wav + FB_RECORDING_HEADER + limit * SAMPLE_BYTES, 0,
           (recording->samples - limit) * SAMPLE_BYTES);
    recording->samples = limit;
}

static void put(uint8_t *to, uint32_t value, int bytes) {
    for (int i = 0; i < bytes; i++) to[i] = (uint8_t)(value >> (8 * i));
}

size_t fb_recording_finish(fb_recording_t *recording) {
    uint8_t *header = recording->wav;
    uint32_t sound = (uint32_t)(recording->samples * SAMPLE_BYTES);
    memcpy(header, "RIFF", 4);
    put(header + 4, FB_RECORDING_HEADER - 8 + sound, 4);
    memcpy(header + 8, "WAVEfmt ", 8);
    put(header + 16, 16, 4); /* the length of what describes the format */
    put(header + 20, 1, 2);  /* PCM */
    put(header + 22, 1, 2);  /* mono */
    put(header + 24, FB_RECORDING_RATE, 4);
    put(header + 28, FB_RECORDING_RATE * SAMPLE_BYTES, 4);
    put(header + 32, SAMPLE_BYTES, 2);
    put(header + 34, 8 * SAMPLE_BYTES, 2);
    memcpy(header + 36, "data", 4);
    put(header + 40, sound, 4);
    return FB_RECORDING_HEADER + sound;
}

void fb_recording_erase(fb_recording_t *recording) {
    if (recording->wav)
        memset(recording->wav, 0, FB_RECORDING_HEADER + recording->samples * SAMPLE_BYTES);
    memset(recording, 0, sizeof(*recording));
}

float fb_recording_level(const int16_t *samples, size_t count) {
    if (!count) return 0.0f;
    float sum = 0.0f;
    for (size_t i = 0; i < count; i++) sum += (float)samples[i] * (float)samples[i];
    float level = sqrtf(sqrtf(sum / (float)count) / 8000.0f);
    return level < 1.0f ? level : 1.0f;
}
