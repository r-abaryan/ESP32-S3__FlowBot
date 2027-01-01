/*
 * What someone says, as a WAV file in memory: mono, 16,000 samples a second,
 * 16 bit. It never gets longer than is allowed.
 */
#ifndef FLOWBOT_RECORDING_H
#define FLOWBOT_RECORDING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FB_RECORDING_RATE 16000
#define FB_RECORDING_HEADER 44

typedef struct {
    uint8_t *wav; /* the caller's memory, or NULL: there is no recording */
    size_t limit, samples;
} fb_recording_t;

/* The memory that a recording of so many seconds needs. */
size_t fb_recording_bytes(uint32_t seconds);
/* memory: fb_recording_bytes(seconds) bytes, aligned for an int16_t. */
void fb_recording_begin(fb_recording_t *recording, void *memory, uint32_t seconds);
/* Where the next samples go, and how many there is room for: 0 once full. */
int16_t *fb_recording_room(fb_recording_t *recording, size_t *samples);
void fb_recording_add(fb_recording_t *recording, size_t samples);
/* Less is allowed now: what is too long already is cut off. */
void fb_recording_shorten(fb_recording_t *recording, uint32_t seconds);
/* Writes the header. Returns the length of the whole file. */
size_t fb_recording_finish(fb_recording_t *recording);
/* Overwrites the sound, and lets go of the memory without freeing it. */
void fb_recording_erase(fb_recording_t *recording);

/* How loud it is, 0..1, so that ordinary speech is about in the middle. */
float fb_recording_level(const int16_t *samples, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* FLOWBOT_RECORDING_H */
