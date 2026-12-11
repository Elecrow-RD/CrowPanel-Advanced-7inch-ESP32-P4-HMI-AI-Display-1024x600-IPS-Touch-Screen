#include "bsp_audio.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define AUDIO_GPIO_SDA   GPIO_NUM_45
#define AUDIO_GPIO_SCL   GPIO_NUM_46
#define AUDIO_GPIO_LRCLK GPIO_NUM_21
#define AUDIO_GPIO_BCLK  GPIO_NUM_22
#define AUDIO_GPIO_DOUT  GPIO_NUM_23
#define AUDIO_GPIO_MCLK  GPIO_NUM_24
#define AUDIO_GPIO_CTRL  GPIO_NUM_30
#define ES8311_ADDRESS   0x18

static const char *TAG = "AUDIO";
static i2c_master_bus_handle_t codec_bus;
static i2c_master_dev_handle_t speaker;
static i2s_chan_handle_t tx_chan;

typedef struct {
    uint8_t reg;
    uint8_t value;
    uint16_t delay_ms;
} codec_register_t;

static esp_err_t open_codec(uint8_t address, i2c_master_dev_handle_t *device)
{
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = 100000,
    };
    return i2c_master_bus_add_device(codec_bus, &config, device);
}

static esp_err_t write_register(i2c_master_dev_handle_t device, uint8_t reg, uint8_t value)
{
    const uint8_t data[] = {reg, value};
    esp_err_t err = ESP_FAIL;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        err = i2c_master_transmit(device, data, sizeof(data), 100);
        if (err == ESP_OK) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    ESP_LOGE(TAG, "Codec register 0x%02X write failed: %s", reg, esp_err_to_name(err));
    return err;
}

static esp_err_t write_registers(i2c_master_dev_handle_t device,
                                 const codec_register_t *registers, size_t count)
{
    for (size_t index = 0; index < count; ++index) {
        ESP_RETURN_ON_ERROR(write_register(device, registers[index].reg, registers[index].value),
                            TAG, "Configure codec");
        if (registers[index].delay_ms != 0) {
            vTaskDelay(pdMS_TO_TICKS(registers[index].delay_ms) + 1);
        }
    }
    return ESP_OK;
}

static esp_err_t mute_speaker(bool mute)
{
    const uint8_t reg = 0x31;
    uint8_t value;
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(speaker, &reg, 1, &value, 1, 100),
                        TAG, "Read ES8311 mute register");
    return write_register(speaker, reg, (value & 0x9F) | (mute ? 0x60 : 0));
}

static esp_err_t open_control_bus(void)
{
    const gpio_config_t amplifier = {
        .pin_bit_mask = 1ULL << AUDIO_GPIO_CTRL,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&amplifier), TAG, "Configure amplifier");
    ESP_RETURN_ON_ERROR(gpio_set_level(AUDIO_GPIO_CTRL, 1), TAG, "Mute amplifier");

    const i2c_master_bus_config_t config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = AUDIO_GPIO_SDA,
        .scl_io_num = AUDIO_GPIO_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&config, &codec_bus);
}

static esp_err_t start_speaker(void)
{
    ESP_RETURN_ON_ERROR(gpio_set_level(AUDIO_GPIO_CTRL, 0), TAG, "Enable amplifier");
    vTaskDelay(pdMS_TO_TICKS(120));
    const esp_err_t err = mute_speaker(false);
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(20));
    } else {
        gpio_set_level(AUDIO_GPIO_CTRL, 1);
    }
    return err;
}

static esp_err_t stop_speaker(void)
{
    vTaskDelay(pdMS_TO_TICKS(40));
    const esp_err_t err = mute_speaker(true);
    gpio_set_level(AUDIO_GPIO_CTRL, 1);
    return err;
}

typedef struct {
    uint32_t sample_rate;
    uint32_t data_bytes;
    uint16_t channels;
    uint16_t bits;
    uint16_t frame_bytes;
} wav_info_t;

static uint16_t read_le16(const uint8_t *data)
{
    return data[0] | (uint16_t)data[1] << 8;
}

static uint32_t read_le32(const uint8_t *data)
{
    return read_le16(data) | (uint32_t)read_le16(data + 2) << 16;
}

static esp_err_t read_wav_info(FILE *file, wav_info_t *info)
{
    uint8_t riff[12];
    if (fread(riff, 1, sizeof(riff), file) != sizeof(riff) ||
        memcmp(riff, "RIFF", 4) || memcmp(riff + 8, "WAVE", 4)) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    uint16_t format = 0;
    uint8_t header[8];
    while (fread(header, 1, sizeof(header), file) == sizeof(header)) {
        const uint32_t chunk_bytes = read_le32(header + 4);
        if (memcmp(header, "data", 4) == 0) {
            const bool supported_bits = info->bits == 8 || info->bits == 16 ||
                                        info->bits == 24 || info->bits == 32;
            if (format != 1 || (info->channels != 1 && info->channels != 2) ||
                !supported_bits || info->frame_bytes != info->channels * (info->bits / 8) ||
                chunk_bytes == 0 || chunk_bytes % info->frame_bytes != 0) {
                return ESP_ERR_NOT_SUPPORTED;
            }
            info->data_bytes = chunk_bytes;
            return ESP_OK;
        }

        uint32_t consumed = 0;
        if (memcmp(header, "fmt ", 4) == 0) {
            uint8_t fmt[16];
            if (chunk_bytes < sizeof(fmt) || fread(fmt, 1, sizeof(fmt), file) != sizeof(fmt)) {
                return ESP_ERR_INVALID_RESPONSE;
            }
            format = read_le16(fmt);
            info->channels = read_le16(fmt + 2);
            info->sample_rate = read_le32(fmt + 4);
            info->frame_bytes = read_le16(fmt + 12);
            info->bits = read_le16(fmt + 14);
            consumed = sizeof(fmt);
        }
        const uint64_t skip = (uint64_t)chunk_bytes - consumed + (chunk_bytes & 1);
        if (skip > LONG_MAX || fseek(file, (long)skip, SEEK_CUR) != 0) {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t configure_speaker(uint32_t sample_rate)
{
    switch (sample_rate) {
    case 8000: case 11025: case 12000: case 16000: case 22050:
    case 24000: case 32000: case 44100: case 48000:
        break;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }

    static const codec_register_t startup[] = {
        {0x44, 0x08, 0}, {0x44, 0x08, 0}, {0x01, 0x30, 0},
        {0x02, 0x00, 0}, {0x03, 0x10, 0}, {0x16, 0x24, 0},
        {0x04, 0x10, 0}, {0x05, 0x00, 0}, {0x0B, 0x00, 0},
        {0x0C, 0x00, 0}, {0x10, 0x1F, 0}, {0x11, 0x7F, 0}, {0x00, 0x80, 5},
    };
    ESP_RETURN_ON_ERROR(write_registers(speaker, startup, sizeof(startup) / sizeof(startup[0])),
                        TAG, "Start ES8311");
    const uint8_t reset_reg = 0;
    uint8_t reset_value;
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(speaker, &reset_reg, 1, &reset_value, 1, 100),
                        TAG, "Read ES8311 reset register");
    ESP_RETURN_ON_ERROR(write_register(speaker, reset_reg, reset_value & 0xBF),
                        TAG, "Release ES8311 reset");
    const uint8_t dac_osr = sample_rate == 8000 || sample_rate == 16000 ? 0x20 : 0x10;
    const codec_register_t configuration[] = {
        {0x01, 0x3F, 0}, {0x02, 0x00, 0}, {0x03, 0x10, 0},
        {0x04, dac_osr, 0}, {0x05, 0x00, 0}, {0x06, 0xE3, 0},
        {0x07, 0x00, 0}, {0x08, 0xFF, 0}, {0x09, 0x0C, 0},
        {0x0A, 0x0C, 0}, {0x13, 0x10, 0}, {0x1B, 0x0A, 0},
        {0x1C, 0x6A, 0}, {0x44, 0x58, 0}, {0x17, 0xBF, 0},
        {0x0E, 0x02, 0}, {0x12, 0x00, 0}, {0x14, 0x1A, 0},
        {0x0D, 0x01, 0}, {0x15, 0x40, 0}, {0x37, 0x08, 0},
        {0x45, 0x00, 0}, {0x32, 0xB7, 0},
    };
    ESP_RETURN_ON_ERROR(write_registers(speaker, configuration,
                        sizeof(configuration) / sizeof(configuration[0])), TAG, "Configure ES8311");
    ESP_RETURN_ON_ERROR(mute_speaker(true), TAG, "Mute ES8311");
    ESP_LOGI(TAG, "ES8311 ready at %lu Hz", (unsigned long)sample_rate);
    return ESP_OK;
}

static esp_err_t open_i2s(uint32_t sample_rate)
{
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channel.auto_clear_after_cb = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&channel, &tx_chan, NULL), TAG, "Create I2S TX");

    const i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = AUDIO_GPIO_MCLK,
            .bclk = AUDIO_GPIO_BCLK,
            .ws = AUDIO_GPIO_LRCLK,
            .dout = AUDIO_GPIO_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
    esp_err_t err = i2s_channel_init_std_mode(tx_chan, &config);
    if (err == ESP_OK) {
        err = i2s_channel_enable(tx_chan);
    }
    if (err != ESP_OK) {
        i2s_del_channel(tx_chan);
        tx_chan = NULL;
    }
    return err;
}

static int16_t wav_sample(const uint8_t *bytes, size_t bytes_per_sample)
{
    if (bytes_per_sample == 1) {
        return ((int32_t)bytes[0] - 128) * 256;
    }
    return (int16_t)read_le16(bytes + bytes_per_sample - 2);
}

static esp_err_t stream_pcm(FILE *file, const wav_info_t *info)
{
    static uint8_t input[1024];
    static int16_t output[512 * 2];
    const size_t bytes_per_sample = info->bits / 8;
    const size_t frames_per_read = sizeof(input) / info->frame_bytes < 512 ?
                                   sizeof(input) / info->frame_bytes : 512;
    uint32_t remaining = info->data_bytes;
    while (remaining > 0) {
        const size_t available_frames = remaining / info->frame_bytes;
        const size_t frames = available_frames < frames_per_read ? available_frames : frames_per_read;
        const size_t input_bytes = frames * info->frame_bytes;
        if (fread(input, 1, input_bytes, file) != input_bytes) {
            return ESP_ERR_INVALID_SIZE;
        }
        for (size_t frame = 0; frame < frames; ++frame) {
            const uint8_t *source = input + frame * info->frame_bytes;
            output[2 * frame] = wav_sample(source, bytes_per_sample);
            output[2 * frame + 1] = wav_sample(source + (info->channels - 1) * bytes_per_sample,
                                               bytes_per_sample);
        }
        const size_t output_bytes = frames * 2 * sizeof(output[0]);
        size_t written = 0;
        ESP_RETURN_ON_ERROR(i2s_channel_write(tx_chan, output, output_bytes, &written, 1000),
                            TAG, "Write WAV samples");
        if (written != output_bytes) {
            return ESP_ERR_INVALID_SIZE;
        }
        remaining -= input_bytes;
    }
    ESP_LOGI(TAG, "Audio playback completed: %lu PCM bytes", (unsigned long)info->data_bytes);
    return ESP_OK;
}

esp_err_t audio_init(void)
{
    ESP_RETURN_ON_ERROR(open_control_bus(), TAG, "Open audio I2C");
    return open_codec(ES8311_ADDRESS, &speaker);
}

esp_err_t Audio_play_wav_sd(const char *filename)
{
    if (!filename) {
        return ESP_ERR_INVALID_ARG;
    }
    FILE *file = fopen(filename, "rb");
    if (!file) {
        const int open_error = errno;
        ESP_LOGE(TAG, "Failed to open WAV file %s: %s", filename, strerror(open_error));
        return open_error == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    }

    wav_info_t info = {0};
    esp_err_t err = read_wav_info(file, &info);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "WAV: %u channels, %lu Hz, %u bits, %lu bytes",
                 info.channels, (unsigned long)info.sample_rate, info.bits,
                 (unsigned long)info.data_bytes);
        err = open_i2s(info.sample_rate);
    }
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(100));
        err = configure_speaker(info.sample_rate);
    }
    if (err == ESP_OK) {
        err = start_speaker();
        if (err == ESP_OK) {
            err = stream_pcm(file, &info);
            const esp_err_t mute_err = stop_speaker();
            if (err == ESP_OK) {
                err = mute_err;
            }
        }
    }
    if (tx_chan) {
        i2s_channel_disable(tx_chan);
        i2s_del_channel(tx_chan);
        tx_chan = NULL;
    }
    fclose(file);
    return err;
}
