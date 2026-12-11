#pragma once

#include "esp_err.h"

esp_err_t audio_init(void);
esp_err_t Audio_play_wav_sd(const char *filename);
