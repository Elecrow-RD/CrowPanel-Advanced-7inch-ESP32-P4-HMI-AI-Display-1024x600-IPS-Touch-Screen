/*---------------------------------------------------------------
 * Header file declarations
 *--------------------------------------------------------------*/
#include "main.h"

/* LDO channels for the board's audio setup. */
static esp_ldo_channel_handle_t ldo4 = NULL;
static esp_ldo_channel_handle_t ldo3 = NULL;

/*---------------------------------------------------------------
 * Initialisation helpers
 *--------------------------------------------------------------*/

/**
 * @brief Halt and print the failing module name once.
 * @param name Module name.
 * @param err  Error code returned by the module.
 */
void init_fail(const char *name, esp_err_t err)
{
    static bool state = false;
    while (1) {
        if (!state) {
            MAIN_ERROR("%s init  [ %s ]", name, esp_err_to_name(err));
            state = true;
        }
        vTaskDelay(1000 / portTICK_PERIOD_MS);
    }
}

/**
 * @brief Mount the SD card and bring up the speaker control bus.
 */
void Init(void)
{
    esp_err_t err;

    /* LDO3 = 2.5 V, LDO4 = 3.3 V. */
    esp_ldo_channel_config_t ldo3_cof = {
        .chan_id = 3,
        .voltage_mv = 2500,
    };
    err = esp_ldo_acquire_channel(&ldo3_cof, &ldo3);
    if (err != ESP_OK) {
        init_fail("ldo3", err);
    }

    esp_ldo_channel_config_t ldo4_cof = {
        .chan_id = 4,
        .voltage_mv = 3300,
    };
    err = esp_ldo_acquire_channel(&ldo4_cof, &ldo4);
    if (err != ESP_OK) {
        init_fail("ldo4", err);
    }

    while ((err = sd_init()) != ESP_OK) {
        MAIN_ERROR("SD card initialization failed [%s], retrying", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
    
    err = audio_init();
    if (err != ESP_OK) {
        init_fail("audio", err);
    }
    vTaskDelay(500 / portTICK_PERIOD_MS);
}

/*---------------------------------------------------------------
 * Application entry point
 *--------------------------------------------------------------*/

/**
 * @brief Main application entry point.
 *
 * Mounts the SD card, brings up audio, then plays the WAV file
 * /sdcard/huahai.wav through the speaker.
 */
void app_main(void)
{
    MAIN_INFO("----------Demo version----------");
    MAIN_INFO("----------Start the test--------");
    Init();

    const esp_err_t err = Audio_play_wav_sd("/sdcard/huahai.wav");
    if (err != ESP_OK) {
        MAIN_ERROR("Playback failed: %s", esp_err_to_name(err));
    }
}
