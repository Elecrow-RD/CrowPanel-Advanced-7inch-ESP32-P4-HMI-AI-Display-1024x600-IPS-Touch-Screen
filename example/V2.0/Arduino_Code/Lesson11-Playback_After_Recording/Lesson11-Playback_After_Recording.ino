/**
 * @file Lesson11-Playback_After_Recording.ino
 * @brief Record from the V2.0 dual microphones and play the result through the speaker.
 *
 * Comments emphasize program structure, hardware intent, and call order
 * while preserving the original executable behavior.
 */

/*---------------------------------------------------------------
 * Dependencies
 * Libraries and board interfaces used by this lesson.
 *--------------------------------------------------------------*/
#include "board_config.h"   // board pin define
#include <Arduino.h>        // Arduino core library. Must be placed at the very top to ensure recognition of Arduino APIs

#include <Wire.h>           // ES7210/ES8311 control bus
#include <ESP_I2S.h>        // Arduino ESP32 I2S library

/*---------------------------------------------------------------
 * Configuration constants
 * Compile-time settings and reusable logging helpers.
 *--------------------------------------------------------------*/
#define MAIN_INFO(fmt, ...)  do { Serial.print("[INFO] "); Serial.printf(fmt, ##__VA_ARGS__); Serial.print("\r\n"); } while (0)
#define MAIN_ERROR(fmt, ...) do { Serial.print("[ERROR] "); Serial.printf(fmt, ##__VA_ARGS__); Serial.print("\r\n"); } while (0)
/*---------------------------------------------------------------
 * Shared lesson state
 * State shared by callbacks, tasks, and Arduino entry points.
 *--------------------------------------------------------------*/


static I2SClass audio_i2s;

static constexpr size_t RECORD_SECONDS = 5;
static constexpr size_t WAV_HEADER_BYTES = 44;
static constexpr uint32_t SAMPLE_RATE = 16000;
static constexpr size_t CHANNEL_COUNT = 2;
static constexpr size_t FRAME_BYTES = CHANNEL_COUNT * sizeof(int16_t);
static constexpr size_t WARMUP_MS = 2000;
static constexpr size_t WARMUP_FRAMES = 512;
static constexpr size_t PLAYBACK_FADE_MS = 40;
static constexpr int32_t PLAYBACK_GAIN = 4;

struct CodecRegister {
    uint8_t address;
    uint8_t reg;
    uint8_t value;
    uint16_t delay_ms;
};

static const CodecRegister ES7210_REGISTER_TABLE[] = {
    {ES7210_I2C_ADDRESS, 0x00, 0xFF, 300},
    {ES7210_I2C_ADDRESS, 0x00, 0x32, 50},
    {ES7210_I2C_ADDRESS, 0x09, 0x30, 0},
    {ES7210_I2C_ADDRESS, 0x0A, 0x30, 0},
    {ES7210_I2C_ADDRESS, 0x23, 0x2A, 0},
    {ES7210_I2C_ADDRESS, 0x22, 0x0A, 0},
    {ES7210_I2C_ADDRESS, 0x21, 0x2A, 0},
    {ES7210_I2C_ADDRESS, 0x20, 0x0A, 0},
    {ES7210_I2C_ADDRESS, 0x11, 0x60, 0},
    {ES7210_I2C_ADDRESS, 0x12, 0x00, 0},
    {ES7210_I2C_ADDRESS, 0x40, 0x43, 0},
    {ES7210_I2C_ADDRESS, 0x41, 0x70, 0},
    {ES7210_I2C_ADDRESS, 0x42, 0x70, 0},
    {ES7210_I2C_ADDRESS, 0x43, 0x1A, 0},
    {ES7210_I2C_ADDRESS, 0x44, 0x1A, 0},
    {ES7210_I2C_ADDRESS, 0x45, 0x1A, 0},
    {ES7210_I2C_ADDRESS, 0x46, 0x1A, 0},
    {ES7210_I2C_ADDRESS, 0x47, 0x00, 0},
    {ES7210_I2C_ADDRESS, 0x48, 0x00, 0},
    {ES7210_I2C_ADDRESS, 0x49, 0x00, 0},
    {ES7210_I2C_ADDRESS, 0x4A, 0x00, 0},
    {ES7210_I2C_ADDRESS, 0x07, 0x20, 0},
    {ES7210_I2C_ADDRESS, 0x02, 0xC1, 0},
    {ES7210_I2C_ADDRESS, 0x04, 0x01, 0},
    {ES7210_I2C_ADDRESS, 0x05, 0x00, 0},
    {ES7210_I2C_ADDRESS, 0x06, 0x04, 0},
    {ES7210_I2C_ADDRESS, 0x4B, 0x00, 0},
    {ES7210_I2C_ADDRESS, 0x4C, 0x00, 0},
    {ES7210_I2C_ADDRESS, 0x1B, 0xBF, 0},
    {ES7210_I2C_ADDRESS, 0x1C, 0xBF, 0},
    {ES7210_I2C_ADDRESS, 0x1D, 0xBF, 0},
    {ES7210_I2C_ADDRESS, 0x1E, 0xBF, 20},
    {ES7210_I2C_ADDRESS, 0x00, 0x71, 0},
    {ES7210_I2C_ADDRESS, 0x00, 0x41, 30},
};

static int16_t conditionSample(int32_t value);
static bool writeCodecRegister(uint8_t address, uint8_t reg, uint8_t value);
static bool readCodecRegister(uint8_t address, uint8_t reg, uint8_t *value);
static bool setEs8311Mute(bool muted);
static bool configureEs7210();
static bool configureEs8311();

/*---------------------------------------------------------------
 * Lesson helper functions
 * Keep related operations together so the execution flow is easy to follow.
 *--------------------------------------------------------------*/
/**
 * @brief Capture both microphone channels, mix them, and play through ES8311.
 *
 * Parameters: None.
 * @return None.
 * @note Called when the lesson requests the corresponding data operation.
 */
void recording()
{
    size_t wav_size = 0;
    const size_t warmup_bytes = WARMUP_FRAMES * FRAME_BYTES;
    uint8_t warmup_buffer[warmup_bytes];
    const size_t warmup_blocks = (WARMUP_MS * SAMPLE_RATE +
                                  WARMUP_FRAMES * 1000 - 1) /
                                 (WARMUP_FRAMES * 1000);

    Serial.printf("Stabilizing both microphones for %u ms...\n", (unsigned)WARMUP_MS);
    for (size_t i = 0; i < warmup_blocks + 4; ++i) {
        if (audio_i2s.readBytes(reinterpret_cast<char *>(warmup_buffer),
                                warmup_bytes) != warmup_bytes) {
            MAIN_ERROR("Microphone warm-up read failed");
            return;
        }
    }

    Serial.printf("Recording %zu seconds from both microphones...\n", RECORD_SECONDS);
    uint8_t *origin_buffer = audio_i2s.recordWAV(RECORD_SECONDS, &wav_size);
    if (origin_buffer == nullptr || wav_size <= WAV_HEADER_BYTES) {
        MAIN_ERROR("Recording failed, I2S error: %d", audio_i2s.lastError());
        free(origin_buffer);
        return;
    }

    const size_t pcm_bytes = wav_size - WAV_HEADER_BYTES;
    if ((pcm_bytes % FRAME_BYTES) != 0) {
        MAIN_ERROR("Recorded stereo PCM data is not frame aligned");
        free(origin_buffer);
        return;
    }

    int16_t *samples = reinterpret_cast<int16_t *>(origin_buffer + WAV_HEADER_BYTES);
    const size_t frame_count = pcm_bytes / FRAME_BYTES;
    const size_t fade_frames = (PLAYBACK_FADE_MS * SAMPLE_RATE) / 1000;

    int16_t min_left = INT16_MAX;
    int16_t max_left = INT16_MIN;
    int16_t min_right = INT16_MAX;
    int16_t max_right = INT16_MIN;
    uint64_t abs_left = 0;
    uint64_t abs_right = 0;
    for (size_t frame = 0; frame < frame_count; ++frame) {
        const int16_t left = samples[2 * frame];
        const int16_t right = samples[2 * frame + 1];
        if (left < min_left) min_left = left;
        if (left > max_left) max_left = left;
        if (right < min_right) min_right = right;
        if (right > max_right) max_right = right;
        abs_left += left < 0 ? (uint32_t)(-(int32_t)left) : (uint32_t)left;
        abs_right += right < 0 ? (uint32_t)(-(int32_t)right) : (uint32_t)right;
    }
    Serial.printf("MIC1/left min=%d max=%d avg_abs=%lu\n", min_left, max_left,
                  (unsigned long)(abs_left / frame_count));
    Serial.printf("MIC2/right min=%d max=%d avg_abs=%lu\n", min_right, max_right,
                  (unsigned long)(abs_right / frame_count));

    for (size_t frame = 0; frame < frame_count; ++frame) {
        const int32_t left = samples[2 * frame];
        const int32_t right = samples[2 * frame + 1];
        int32_t mixed = ((left + right) / 2) * PLAYBACK_GAIN;
        if (frame < fade_frames) {
            mixed = (mixed * (int32_t)frame) / (int32_t)fade_frames;
        }
        const size_t frames_left = frame_count - frame - 1;
        if (frames_left < fade_frames) {
            mixed = (mixed * (int32_t)frames_left) / (int32_t)fade_frames;
        }
        samples[2 * frame] = conditionSample(mixed);
        samples[2 * frame + 1] = samples[2 * frame];
    }

    Serial.printf("Recording end, %zu PCM bytes\n", pcm_bytes);
    Serial.println("Playing the mixed dual-microphone recording...");
    digitalWrite(AUDIO_GPIO_CTRL, AUDIO_POWER_ENABLE);  // Enable audio power
    delay(120);
    setEs8311Mute(false);
    delay(20);
    const size_t written = audio_i2s.write(
        reinterpret_cast<uint8_t *>(samples), pcm_bytes
    );
    setEs8311Mute(true);
    delay(20);
    digitalWrite(AUDIO_GPIO_CTRL, AUDIO_POWER_DISABLE); // Disable audio power

    if (written != pcm_bytes) {
        Serial.printf(
            "I2S write failed, error=%d, written=%zu/%zu\n",
            audio_i2s.lastError(), written, pcm_bytes
        );
    } else {
        Serial.println("Playback complete");
    }

    free(origin_buffer);
}

static int16_t conditionSample(int32_t value)
{
    const int32_t magnitude = value < 0 ? -value : value;
    if (magnitude > 26000) {
        const int32_t sign = value < 0 ? -1 : 1;
        value = sign * (26000 + (magnitude - 26000) / 8);
    }
    if (value > 32767) {
        value = 32767;
    } else if (value < -32768) {
        value = -32768;
    }
    return (int16_t)value;
}

static bool writeCodecRegister(uint8_t address, uint8_t reg, uint8_t value)
{
    for (uint8_t attempt = 0; attempt < 4; ++attempt) {
        Wire.beginTransmission(address);
        Wire.write(reg);
        Wire.write(value);
        if (Wire.endTransmission(true) == 0) {
            return true;
        }
        delay(20);
    }
    MAIN_ERROR("I2C write failed: address=0x%02X register=0x%02X", address, reg);
    return false;
}

static bool readCodecRegister(uint8_t address, uint8_t reg, uint8_t *value)
{
    for (uint8_t attempt = 0; attempt < 4; ++attempt) {
        Wire.beginTransmission(address);
        Wire.write(reg);
        if (Wire.endTransmission(false) == 0 && Wire.requestFrom(address, (uint8_t)1, (uint8_t)true) == 1 && Wire.available()) {
            *value = Wire.read();
            return true;
        }
        delay(20);
    }
    MAIN_ERROR("I2C read failed: address=0x%02X register=0x%02X", address, reg);
    return false;
}

static bool configureEs7210()
{
    for (const CodecRegister &entry : ES7210_REGISTER_TABLE) {
        if (!writeCodecRegister(entry.address, entry.reg, entry.value)) {
            return false;
        }
        if (entry.delay_ms != 0) {
            delay(entry.delay_ms);
        }
    }
    return true;
}

static bool configureEs8311()
{
    const CodecRegister startup[] = {
        {ES8311_I2C_ADDRESS, 0x44, 0x08, 0},
        {ES8311_I2C_ADDRESS, 0x44, 0x08, 0},
        {ES8311_I2C_ADDRESS, 0x01, 0x30, 0},
        {ES8311_I2C_ADDRESS, 0x02, 0x00, 0},
        {ES8311_I2C_ADDRESS, 0x03, 0x10, 0},
        {ES8311_I2C_ADDRESS, 0x16, 0x24, 0},
        {ES8311_I2C_ADDRESS, 0x04, 0x10, 0},
        {ES8311_I2C_ADDRESS, 0x05, 0x00, 0},
        {ES8311_I2C_ADDRESS, 0x0B, 0x00, 0},
        {ES8311_I2C_ADDRESS, 0x0C, 0x00, 0},
        {ES8311_I2C_ADDRESS, 0x10, 0x1F, 0},
        {ES8311_I2C_ADDRESS, 0x11, 0x7F, 0},
        {ES8311_I2C_ADDRESS, 0x00, 0x80, 5},
        {ES8311_I2C_ADDRESS, 0x00, 0x80, 0},
        {ES8311_I2C_ADDRESS, 0x01, 0x3F, 0},
        {ES8311_I2C_ADDRESS, 0x13, 0x10, 0},
        {ES8311_I2C_ADDRESS, 0x1B, 0x0A, 0},
        {ES8311_I2C_ADDRESS, 0x1C, 0x6A, 0},
        {ES8311_I2C_ADDRESS, 0x44, 0x58, 0},
        {ES8311_I2C_ADDRESS, 0x02, 0x00, 0},
        {ES8311_I2C_ADDRESS, 0x05, 0x00, 0},
        {ES8311_I2C_ADDRESS, 0x03, 0x10, 0},
        {ES8311_I2C_ADDRESS, 0x04, 0x20, 0},
        {ES8311_I2C_ADDRESS, 0x07, 0x00, 0},
        {ES8311_I2C_ADDRESS, 0x08, 0xFF, 0},
        {ES8311_I2C_ADDRESS, 0x06, 0x0F, 0},
        {ES8311_I2C_ADDRESS, 0x09, 0x0C, 0},
        {ES8311_I2C_ADDRESS, 0x0A, 0x4C, 0},
        {ES8311_I2C_ADDRESS, 0x17, 0xBF, 0},
        {ES8311_I2C_ADDRESS, 0x0E, 0x02, 0},
        {ES8311_I2C_ADDRESS, 0x12, 0x00, 0},
        {ES8311_I2C_ADDRESS, 0x14, 0x1A, 0},
        {ES8311_I2C_ADDRESS, 0x0D, 0x01, 0},
        {ES8311_I2C_ADDRESS, 0x15, 0x40, 0},
        {ES8311_I2C_ADDRESS, 0x37, 0x08, 0},
        {ES8311_I2C_ADDRESS, 0x45, 0x00, 0},
        {ES8311_I2C_ADDRESS, 0x32, 0xCB, 0},
    };
    for (const CodecRegister &entry : startup) {
        if (!writeCodecRegister(entry.address, entry.reg, entry.value)) {
            return false;
        }
        if (entry.delay_ms != 0) {
            delay(entry.delay_ms);
        }
    }
    return setEs8311Mute(true);
}

static bool setEs8311Mute(bool muted)
{
    uint8_t value = 0;
    if (!readCodecRegister(ES8311_I2C_ADDRESS, 0x31, &value)) {
        return false;
    }
    value = (uint8_t)(value & 0x9F);
    if (muted) {
        value = (uint8_t)(value | 0x60);
    }
    return writeCodecRegister(ES8311_I2C_ADDRESS, 0x31, value);
}

/**
 * @brief Configure the shared I2S bus and both external audio codecs.
 *
 * Parameters: None.
 * @return None.
 * @note Called during lesson setup before the related hardware is used.
 */
void mic_loudspeaker_init()
{
    pinMode(AUDIO_GPIO_CTRL, OUTPUT);
    digitalWrite(AUDIO_GPIO_CTRL, AUDIO_POWER_DISABLE);

    if (!Wire.begin(AUDIO_I2C_SDA, AUDIO_I2C_SCL, 100000)) {
        MAIN_ERROR("I2C initialization failed");
        while (true) delay(1000);
    }
    Wire.setTimeOut(100);

    audio_i2s.setPins(AUDIO_GPIO_BCLK, AUDIO_GPIO_LRCLK, AUDIO_GPIO_DOUT,
                      AUDIO_GPIO_DIN, AUDIO_GPIO_MCLK);
    if (!audio_i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                         I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
        MAIN_ERROR("Shared standard I2S initialization failed");
        while (true) delay(1000);
    }

    delay(100);
    MAIN_INFO("Configuring ES7210 dual-microphone ADC...");
    if (!configureEs7210()) {
        MAIN_ERROR("ES7210 initialization failed");
        while (true) delay(1000);
    }
    MAIN_INFO("Configuring ES8311 speaker DAC...");
    if (!configureEs8311()) {
        MAIN_ERROR("ES8311 initialization failed");
        while (true) delay(1000);
    }
    MAIN_INFO("V2.0 dual-microphone and speaker audio path ready");
}


/*---------------------------------------------------------------
 * Arduino entry points
 * The Arduino runtime calls setup() once and loop() repeatedly.
 *--------------------------------------------------------------*/
/**
 * @brief Initialize the hardware and services needed to record microphone audio and play the captured samples.
 *
 * Parameters: None.
 * @return None.
 * @note Called once by the Arduino runtime after reset.
 */
void setup() {
    // Initialize the default Serial for debugging (UART0)
    Serial.begin(115200);

    mic_loudspeaker_init();
}

/**
 * @brief Continue the runtime workflow used to record microphone audio and play the captured samples.
 *
 * Parameters: None.
 * @return None.
 * @note Called repeatedly by the Arduino runtime after setup() returns.
 */
void loop() {
    recording();
    delay(500);
}
