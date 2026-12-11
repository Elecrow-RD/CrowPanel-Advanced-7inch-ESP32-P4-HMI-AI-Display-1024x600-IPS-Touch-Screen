#include "bsp_mic.h"

#include <stdint.h>
#include <stdlib.h>

#include "bsp_audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#define CHANNEL_COUNT 2
#define READ_FRAMES 512
#define MAX_RECORD_SECONDS 60
#define PLAYBACK_GAIN 4
#define FADE_FRAMES (AUDIO_SAMPLE_RATE * 40 / 1000)

static const char *TAG = "MIC";

static int16_t mix_frame(int32_t left, int32_t right, size_t fade)
{
    int32_t mixed = (left + right) * PLAYBACK_GAIN / 2;
    if (fade < FADE_FRAMES) {
        mixed = mixed * (int32_t)fade / FADE_FRAMES;
    }
    if (mixed > INT16_MAX) {
        return INT16_MAX;
    }
    if (mixed < INT16_MIN) {
        return INT16_MIN;
    }
    return mixed;
}

esp_err_t mic_read_to_audio(size_t record_seconds)
{
    if (record_seconds == 0 || record_seconds > MAX_RECORD_SECONDS) {
        return ESP_ERR_INVALID_ARG;
    }

    const size_t frames = AUDIO_SAMPLE_RATE * record_seconds;
    const size_t pcm_bytes = frames * CHANNEL_COUNT * sizeof(int16_t);
    int16_t *samples = heap_caps_malloc(pcm_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!samples) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "Stabilizing stereo microphones");
    esp_err_t err = ESP_OK;
    const size_t warmup_bytes = READ_FRAMES * CHANNEL_COUNT * sizeof(int16_t);
    for (size_t discarded = 0; discarded < 2 * AUDIO_SAMPLE_RATE && err == ESP_OK;
         discarded += READ_FRAMES) {
        err = audio_read(samples, warmup_bytes);
    }

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Recording %zu seconds from both microphones", record_seconds);
        err = audio_read(samples, pcm_bytes);
    }

    if (err == ESP_OK) {
        uint64_t left_abs = 0;
        uint64_t right_abs = 0;
        for (size_t frame = 0; frame < frames; ++frame) {
            const int32_t left = samples[CHANNEL_COUNT * frame];
            const int32_t right = samples[CHANNEL_COUNT * frame + 1];
            left_abs += abs(left);
            right_abs += abs(right);

            const size_t remaining = frames - frame - 1;
            const size_t fade = frame < remaining ? frame : remaining;
            const int16_t mixed = mix_frame(left, right, fade);
            samples[CHANNEL_COUNT * frame] = mixed;
            samples[CHANNEL_COUNT * frame + 1] = mixed;
        }
        ESP_LOGI(TAG, "Recorded %zu PCM bytes, MIC1 avg_abs=%lu, MIC2 avg_abs=%lu",
                 pcm_bytes, (unsigned long)(left_abs / frames), (unsigned long)(right_abs / frames));
        err = audio_play(samples, pcm_bytes);
    }
    free(samples);
    return err;
}
