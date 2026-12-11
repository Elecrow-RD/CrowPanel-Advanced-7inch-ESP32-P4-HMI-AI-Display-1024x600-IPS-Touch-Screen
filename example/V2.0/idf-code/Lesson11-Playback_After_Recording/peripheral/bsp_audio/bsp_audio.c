#include "bsp_audio.h"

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

#define ES7210_ADDRESS 0x41
#define AUDIO_GPIO_DIN GPIO_NUM_25

static i2s_chan_handle_t rx_chan;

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

static esp_err_t open_i2s(void)
{
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channel.auto_clear_after_cb = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&channel, &tx_chan, &rx_chan), TAG, "Create I2S channels");

    const i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = AUDIO_GPIO_MCLK,
            .bclk = AUDIO_GPIO_BCLK,
            .ws = AUDIO_GPIO_LRCLK,
            .dout = AUDIO_GPIO_DOUT,
            .din = AUDIO_GPIO_DIN,
        },
    };
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(tx_chan, &config), TAG, "Init I2S TX");
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(rx_chan, &config), TAG, "Init I2S RX");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(tx_chan), TAG, "Enable I2S TX");
    return i2s_channel_enable(rx_chan);
}

esp_err_t audio_init(void)
{
    static const codec_register_t mic_registers[] = {
        {0x00, 0xFF, 300},
        {0x00, 0x32, 50},
        {0x09, 0x30, 0},
        {0x0A, 0x30, 0},
        {0x23, 0x2A, 0},
        {0x22, 0x0A, 0},
        {0x21, 0x2A, 0},
        {0x20, 0x0A, 0},
        {0x11, 0x60, 0},
        {0x12, 0x00, 0},
        {0x40, 0x43, 0},
        {0x41, 0x70, 0},
        {0x42, 0x70, 0},
        {0x43, 0x1A, 0},
        {0x44, 0x1A, 0},
        {0x45, 0x1A, 0},
        {0x46, 0x1A, 0},
        {0x47, 0x00, 0},
        {0x48, 0x00, 0},
        {0x49, 0x00, 0},
        {0x4A, 0x00, 0},
        {0x07, 0x20, 0},
        {0x02, 0xC1, 0},
        {0x04, 0x01, 0},
        {0x05, 0x00, 0},
        {0x06, 0x04, 0},
        {0x4B, 0x00, 0},
        {0x4C, 0x00, 0},
        {0x1B, 0xBF, 0},
        {0x1C, 0xBF, 0},
        {0x1D, 0xBF, 0},
        {0x1E, 0xBF, 20},
        {0x00, 0x71, 0},
        {0x00, 0x41, 30},
    };
    static const codec_register_t speaker_registers[] = {
        {0x44, 0x08, 0},
        {0x44, 0x08, 0},
        {0x01, 0x30, 0},
        {0x02, 0x00, 0},
        {0x03, 0x10, 0},
        {0x16, 0x24, 0},
        {0x04, 0x10, 0},
        {0x05, 0x00, 0},
        {0x0B, 0x00, 0},
        {0x0C, 0x00, 0},
        {0x10, 0x1F, 0},
        {0x11, 0x7F, 0},
        {0x00, 0x80, 5},
        {0x00, 0x80, 0},
        {0x01, 0x3F, 0},
        {0x13, 0x10, 0},
        {0x1B, 0x0A, 0},
        {0x1C, 0x6A, 0},
        {0x44, 0x58, 0},
        {0x02, 0x00, 0},
        {0x05, 0x00, 0},
        {0x03, 0x10, 0},
        {0x04, 0x20, 0},
        {0x07, 0x00, 0},
        {0x08, 0xFF, 0},
        {0x06, 0x0F, 0},
        {0x09, 0x0C, 0},
        {0x0A, 0x4C, 0},
        {0x17, 0xBF, 0},
        {0x0E, 0x02, 0},
        {0x12, 0x00, 0},
        {0x14, 0x1A, 0},
        {0x0D, 0x01, 0},
        {0x15, 0x40, 0},
        {0x37, 0x08, 0},
        {0x45, 0x00, 0},
        {0x32, 0xCB, 0},
    };
    i2c_master_dev_handle_t microphones;
    ESP_RETURN_ON_ERROR(open_control_bus(), TAG, "Open audio I2C");
    ESP_RETURN_ON_ERROR(open_i2s(), TAG, "Start shared I2S");
    vTaskDelay(pdMS_TO_TICKS(100));

    ESP_RETURN_ON_ERROR(open_codec(ES7210_ADDRESS, &microphones), TAG, "Open ES7210");
    ESP_RETURN_ON_ERROR(write_registers(microphones, mic_registers,
                        sizeof(mic_registers) / sizeof(mic_registers[0])), TAG, "Configure ES7210");
    ESP_LOGI(TAG, "ES7210 stereo microphone input ready");

    ESP_RETURN_ON_ERROR(open_codec(ES8311_ADDRESS, &speaker), TAG, "Open ES8311");
    ESP_RETURN_ON_ERROR(write_registers(speaker, speaker_registers,
                        sizeof(speaker_registers) / sizeof(speaker_registers[0])), TAG, "Configure ES8311");
    ESP_RETURN_ON_ERROR(mute_speaker(true), TAG, "Mute ES8311");
    ESP_LOGI(TAG, "ES8311 speaker output ready");
    return ESP_OK;
}

esp_err_t audio_read(void *buffer, size_t size)
{
    size_t received = 0;
    const esp_err_t err = i2s_channel_read(rx_chan, buffer, size, &received, 1000);
    return err == ESP_OK && received != size ? ESP_ERR_INVALID_SIZE : err;
}

esp_err_t audio_play(const void *buffer, size_t size)
{
    ESP_RETURN_ON_ERROR(start_speaker(), TAG, "Enable ES8311");
    size_t sent = 0;
    esp_err_t err = i2s_channel_write(tx_chan, buffer, size, &sent, 1000);
    const esp_err_t mute_err = stop_speaker();
    if (err == ESP_OK && sent != size) {
        err = ESP_ERR_INVALID_SIZE;
    }
    return err == ESP_OK ? mute_err : err;
}
