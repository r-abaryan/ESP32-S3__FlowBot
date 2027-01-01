/* The WAV file, to the byte, and its limit, to the sample. */
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "flowbot/recording.h"

static uint32_t number(const uint8_t *from, int bytes) {
    uint32_t value = 0;
    for (int i = 0; i < bytes; i++) value |= (uint32_t)from[i] << (8 * i);
    return value;
}

static void test_file(void) {
    static uint8_t memory[44 + 32000];
    CHECK(fb_recording_bytes(1) == sizeof(memory), "the memory for a second");
    CHECK(fb_recording_bytes(60) == 1920044, "and for a minute");
    fb_recording_t recording;
    fb_recording_begin(&recording, memory, 1);
    size_t room;
    int16_t *to = fb_recording_room(&recording, &room);
    CHECK((uint8_t *)to == memory + 44 && room == 16000, "the sound comes after the header");
    to[0] = 0x1234;
    to[1] = -2;
    fb_recording_add(&recording, 2);
    CHECK(fb_recording_finish(&recording) == 48, "the length of the file");
    static const uint8_t expected[48] = {
        'R', 'I', 'F', 'F', 40, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,
        1, 0, 1, 0, 0x80, 0x3E, 0, 0, 0, 0x7D, 0, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a', 4, 0, 0, 0,
        0x34, 0x12, 0xFE, 0xFF};
    CHECK(memcmp(memory, expected, sizeof(expected)) == 0, "the file, byte by byte");
    fb_recording_erase(&recording);
    bool zero = true;
    for (int i = 0; i < 48; i++) zero = zero && memory[i] == 0;
    CHECK(zero && !recording.wav && recording.samples == 0, "nothing is left of it");
    fb_recording_erase(&recording);
    CHECK(!recording.wav, "erasing nothing is fine");
}

static void test_limit(void) {
    size_t bytes = fb_recording_bytes(2);
    uint8_t *memory = malloc(bytes + 2);
    memory[bytes] = memory[bytes + 1] = 0x5A;
    fb_recording_t recording;
    fb_recording_begin(&recording, memory, 2);
    size_t room, pieces = 0;
    for (;;) {
        int16_t *to = fb_recording_room(&recording, &room);
        if (!room) break;
        size_t piece = room < 257 ? room : 257;
        memset(to, 1, piece * 2);
        fb_recording_add(&recording, piece);
        pieces++;
    }
    CHECK(pieces == 125 && recording.samples == 32000, "exactly two seconds");
    fb_recording_add(&recording, 1);
    CHECK(recording.samples == 32000, "not one sample more");
    CHECK(fb_recording_finish(&recording) == bytes, "the file fills its memory");
    CHECK(number(memory + 4, 4) == bytes - 8 && number(memory + 40, 4) == 64000, "and says so");
    CHECK(memory[bytes] == 0x5A && memory[bytes + 1] == 0x5A, "nothing is written behind it");
    free(memory);
}

static void test_shorten(void) {
    size_t bytes = fb_recording_bytes(3);
    uint8_t *memory = malloc(bytes);
    fb_recording_t recording;
    fb_recording_begin(&recording, memory, 3);
    size_t room;
    memset(fb_recording_room(&recording, &room), 1, 40000 * 2);
    fb_recording_add(&recording, 40000);
    fb_recording_shorten(&recording, 5);
    fb_recording_room(&recording, &room);
    CHECK(room == 8000, "it never gets longer");
    fb_recording_shorten(&recording, 2);
    fb_recording_room(&recording, &room);
    CHECK(room == 0 && recording.samples == 32000, "what is too long is cut off");
    CHECK(memory[44 + 63999] == 1 && memory[44 + 64000] == 0 && memory[44 + 79999] == 0, "and erased");
    CHECK(fb_recording_finish(&recording) == fb_recording_bytes(2) && number(memory + 40, 4) == 64000, "the header says so");
    fb_recording_erase(&recording);
    fb_recording_shorten(&recording, 1);
    CHECK(!recording.wav, "without a recording nothing happens");
    free(memory);
}

static void test_level(void) {
    static int16_t samples[256];
    CHECK(fb_recording_level(samples, 256) == 0.0f, "silence");
    CHECK(fb_recording_level(samples, 0) == 0.0f, "no sound at all");
    for (int i = 0; i < 256; i++) samples[i] = i % 2 ? 2000 : -2000;
    float speech = fb_recording_level(samples, 256);
    CHECK(speech > 0.4f && speech < 0.6f, "speech is about in the middle");
    for (int i = 0; i < 256; i++) samples[i] = i % 2 ? 32767 : -32768;
    CHECK(fb_recording_level(samples, 256) == 1.0f, "never above 1");
}

int main(void) {
    test_file();
    test_limit();
    test_shorten();
    test_level();
    return finish("recording");
}
