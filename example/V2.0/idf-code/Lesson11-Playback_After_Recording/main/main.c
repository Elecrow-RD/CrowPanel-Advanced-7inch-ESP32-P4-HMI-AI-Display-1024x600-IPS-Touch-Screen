#include "main.h"

void app_main(void)
{
    MAIN_INFO("Record 5 seconds from both microphones and play it back");
    esp_err_t err = audio_init();
    if (err != ESP_OK) {
        MAIN_ERROR("Audio initialization failed: %s", esp_err_to_name(err));
        return;
    }

    err = mic_read_to_audio(5);
    if (err == ESP_OK) {
        MAIN_INFO("Playback done");
    } else {
        MAIN_ERROR("Record/playback failed: %s", esp_err_to_name(err));
    }
}
