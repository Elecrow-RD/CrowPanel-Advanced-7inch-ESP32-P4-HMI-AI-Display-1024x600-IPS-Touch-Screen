/**
 * @file board_config.h
 * @brief Teaching example that demonstrates how to read a WAV file from the SD card and play it through I2S.
 *
 * Comments emphasize program structure, hardware intent, and call order
 * while preserving the original executable behavior.
 */

#pragma once

/*********************** Pin define ***********************/
// SD card GPIO with SD_MMC
#define SD_GPIO_MMC_CLK     (43)
#define SD_GPIO_MMC_CMD     (44)
#define SD_GPIO_MMC_D0      (39)
// SD card GPIO with SPI
#define SD_GPIO_SPI_CLK     SD_GPIO_MMC_CLK
#define SD_GPIO_SPI_MOSI    SD_GPIO_MMC_CMD
#define SD_GPIO_SPI_MISO    SD_GPIO_MMC_D0

#define AUDIO_GPIO_CTRL         (30)    // External speaker amplifier enable, active low
#define AUDIO_POWER_ENABLE      (LOW)
#define AUDIO_POWER_DISABLE     (HIGH)

#define AUDIO_GPIO_MCLK         (24)
#define AUDIO_GPIO_LRCLK        (21)
#define AUDIO_GPIO_BCLK         (22)
#define AUDIO_GPIO_SDATA        (23)

#define AUDIO_I2C_SDA           (45)
#define AUDIO_I2C_SCL           (46)
#define ES8311_I2C_ADDRESS      (0x18)
/*********************** Pin define ***********************/
