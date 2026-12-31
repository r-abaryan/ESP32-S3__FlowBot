/* The microphone's own task: records, and sends the recording, while the
 * display and the network go on. */
#ifndef FLOWBOT_FW_MIC_H
#define FLOWBOT_FW_MIC_H

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "board_drivers.h"
#include "flowbot/talk.h"

/* It tells app_events when a recording is full or did not work, and after each
 * FB_TALK_SEND what became of it. False: no memory for the task. */
bool fb_mic_start(fb_board_t *board, QueueHandle_t app_events);
/* seconds: with FB_TALK_START, how long the recording may get. */
void fb_mic_do(fb_talk_command_t command, uint32_t seconds);
/* How loud it is now, 0..1. */
float fb_mic_level(void);

#endif
