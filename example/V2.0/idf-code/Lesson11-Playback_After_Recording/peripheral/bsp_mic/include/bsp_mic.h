#pragma once

#include <stddef.h>
#include "esp_err.h"

esp_err_t mic_read_to_audio(size_t record_seconds);
