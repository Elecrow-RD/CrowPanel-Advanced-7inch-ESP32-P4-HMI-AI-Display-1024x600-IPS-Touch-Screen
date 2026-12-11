#pragma once

#include <stddef.h>
#include "esp_err.h"

#define AUDIO_SAMPLE_RATE 16000

esp_err_t audio_init(void);
esp_err_t audio_read(void *buffer, size_t size);
esp_err_t audio_play(const void *buffer, size_t size);
