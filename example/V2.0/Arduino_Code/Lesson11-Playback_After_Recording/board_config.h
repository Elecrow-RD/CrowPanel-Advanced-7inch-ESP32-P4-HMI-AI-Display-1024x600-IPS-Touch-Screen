/**
 * @file board_config.h
 * @brief Teaching example that demonstrates how to record microphone audio and play the captured samples.
 *
 * Comments emphasize program structure, hardware intent, and call order
 * while preserving the original executable behavior.
 */

#pragma once

/*********************** Pin define ***********************/
#define AUDIO_GPIO_CTRL         (30)    // External speaker amplifier enable, active low
#define AUDIO_POWER_ENABLE      (LOW)
#define AUDIO_POWER_DISABLE     (HIGH)

// V2.0 audio bus: ES7210 dual-microphone ADC and ES8311 speaker DAC.
#define AUDIO_GPIO_MCLK         (24)
#define AUDIO_GPIO_LRCLK        (21)
#define AUDIO_GPIO_BCLK         (22)
#define AUDIO_GPIO_DOUT         (23)    // ESP32-P4 -> ES8311
#define AUDIO_GPIO_DIN          (25)    // ES7210 -> ESP32-P4

#define AUDIO_I2C_SDA          (45)
#define AUDIO_I2C_SCL          (46)
#define ES7210_I2C_ADDRESS     (0x41)
#define ES8311_I2C_ADDRESS     (0x18)
/*********************** Pin define ***********************/
