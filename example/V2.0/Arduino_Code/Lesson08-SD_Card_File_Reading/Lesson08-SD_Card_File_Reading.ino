/**
 * @file Lesson08-SD_Card_File_Reading.ino
 * @brief Teaching example that demonstrates how to mount the SD card and demonstrate common file operations.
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

#include <string.h>         // Include standard string manipulation functions
#include <esp_log.h>        // ESP-IDF logging library
#include <esp_err.h>        // ESP-IDF error codes
#include <sys/unistd.h>         // Include system calls for file handling
#include <sys/stat.h>           // Include functions for file status and permissions
#include <esp_vfs_fat.h>        // Include ESP-IDF FAT filesystem support for SD card
#include <sdmmc_cmd.h>          // Include SDMMC card command definitions and helpers
#include <driver/sdmmc_host.h>  // Include SDMMC host driver for SD card communication
#include <esp_ldo_regulator.h>  // Enable the board power rails before peripheral initialization

/*---------------------------------------------------------------
 * Configuration constants
 * Compile-time settings and reusable logging helpers.
 *--------------------------------------------------------------*/
#define PRINTF_ORIGINAL(fmt, ...) Serial.printf(fmt, ##__VA_ARGS__);
#define PRINTF_PRINT(fmt, ...)    Serial.print(fmt);
#define PRINTF_LN(fmt, ...)       Serial.println(fmt);

#define PRINTF_ERROR(fmt, ...)      do { \
                                        Serial.print("[ERROR] "); \
                                        Serial.printf(fmt, ##__VA_ARGS__); \
                                        Serial.print("\r\n"); \
                                    } while(0)  
#define PRINTF_WARN(fmt, ...)       do { \
                                        Serial.print("[WARN] "); \
                                        Serial.printf(fmt, ##__VA_ARGS__); \
                                        Serial.print("\r\n"); \
                                    } while(0)  
#define PRINTF_INFO(fmt, ...)       do { \
                                        Serial.print("[INFO] "); \
                                        Serial.printf(fmt, ##__VA_ARGS__); \
                                        Serial.print("\r\n"); \
                                    } while(0)  
#define PRINTF_DEBUG(fmt, ...)      do { \
                                        Serial.print("[DEBUG] "); \
                                        Serial.printf(fmt, ##__VA_ARGS__); \
                                        Serial.print("\r\n"); \
                                    } while(0)

#define MAIN_INFO(fmt, ...)         PRINTF_INFO(fmt, ##__VA_ARGS__)   // Info level log macro
#define MAIN_ERROR(fmt, ...)        PRINTF_ERROR(fmt, ##__VA_ARGS__)  // Error level log macro

#define SD_INFO(fmt, ...)           PRINTF_INFO(fmt, ##__VA_ARGS__) 
#define SD_ERROR(fmt, ...)          PRINTF_ERROR(fmt, ##__VA_ARGS__)

#define EXAMPLE_MAX_CHAR_SIZE 64   // Maximum character buffer size for file read/write operations
#define SD_MOUNT_POINT "/sdcard"   // Default SD card mount point path
/*---------------------------------------------------------------
 * Shared lesson state
 * State shared by callbacks, tasks, and Arduino entry points.
 *--------------------------------------------------------------*/
// Holds the card descriptor returned by the SDMMC mount routine.
static sdmmc_card_t *card;

static esp_ldo_channel_handle_t ldo3_handle = nullptr;
static esp_ldo_channel_handle_t ldo4_handle = nullptr;

// Stores the mount path reused by all file operations.
const char sd_mount_point[] = SD_MOUNT_POINT;

TaskHandle_t sd_task_handle = nullptr;   // Task handle for the SD card test task

/*---------------------------------------------------------------
 * Lesson helper functions
 * Keep related operations together so the execution flow is easy to follow.
 *--------------------------------------------------------------*/
/**
 * @brief Create or truncate a file on the mounted SD card.
 *
 * @param filename Path of the file to access on the mounted SD card.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called by the lesson workflow when this helper operation is required.
 */
esp_err_t create_file(const char *filename)
{
    SD_INFO("Creating file %s", filename);
    FILE *file = fopen(filename, "wb");
    if (!file)
    {
        SD_ERROR("Failed to create file");
        return ESP_FAIL;
    }
    fclose(file);
    SD_INFO("File created");
    return ESP_OK;
}

/**
 * @brief Write a null-terminated text string to an SD-card file.
 *
 * @param filename Path of the file to access on the mounted SD card.
 * @param data Null-terminated text written to the file.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called when the lesson requests the corresponding data operation.
 */
esp_err_t write_string_file(const char *filename, const char *data)
{
    SD_INFO("Opening file %s", filename);
    FILE *file = fopen(filename, "w");
    if (!file)
    {
        SD_ERROR("Failed to open file for writing string");
        return ESP_FAIL;
    }
    const int written = fprintf(file, "%s", data);
    const int close_result = fclose(file);
    if (written < 0 || close_result != 0)
    {
        SD_ERROR("Failed to write string data");
        return ESP_FAIL;
    }
    SD_INFO("File written");
    return ESP_OK;
}

/**
 * @brief Read and print the text stored in an SD-card file.
 *
 * @param filename Path of the file to access on the mounted SD card.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called when the lesson needs to obtain or process new data.
 */
esp_err_t read_string_file(const char *filename)
{
    SD_INFO("Reading file %s", filename);
    FILE *file = fopen(filename, "r");
    if (!file)
    {
        SD_ERROR("Failed to open file for reading string");

        return ESP_FAIL;
    }
    char line[EXAMPLE_MAX_CHAR_SIZE];
    if (fgets(line, sizeof(line), file) == nullptr)
    {
        fclose(file);
        SD_ERROR("Failed to read string data");
        return ESP_FAIL;
    }
    fclose(file);

    char *pos = strchr(line, '\n');
    if (pos)
    {
        *pos = '\0';
        SD_INFO("Read a line from file: '%s'", line);
    }
    else
        SD_INFO("Read from file: '%s'", line);
    return ESP_OK;
}

/**
 * @brief Write a fixed number of bytes to an SD-card file.
 *
 * @param filename Path of the file to access on the mounted SD card.
 * @param data Buffer containing the bytes to write.
 * @param size Number of bytes to transfer.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called when the lesson requests the corresponding data operation.
 */
esp_err_t write_file(const char *filename, const void *data, size_t size)
{
    size_t success_size = 0;
    FILE *file = fopen(filename, "wb");
    if (!file)
    {
        SD_ERROR("Failed to open file for writing");
        return ESP_FAIL;
    }
    success_size = fwrite(data, 1, size, file);
    if (success_size != size)
    {
        fclose(file);
        SD_ERROR("Failed to write file");
        return ESP_FAIL;
    }
    else
    {
        fclose(file);
        SD_INFO("File written");
    }
    return ESP_OK;
}

/**
 * @brief Write data at a selected byte offset in an SD-card file.
 *
 * @param filename Path of the file to access on the mounted SD card.
 * @param data Buffer containing the bytes to write.
 * @param size Number of bytes to transfer.
 * @param seek Byte offset at which writing begins.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called when the lesson requests the corresponding data operation.
 */
esp_err_t write_file_seek(const char *filename, const void *data, size_t size, int32_t seek)
{
    size_t success_size = 0;
    FILE *file = fopen(filename, "r+b");
    if (!file)
    {
        file = fopen(filename, "wb");
    }
    if (!file)
    {
        SD_ERROR("Failed to open file for writing");
        return ESP_FAIL;
    }
    if (fseek(file, seek, SEEK_SET) != 0)
    {
        fclose(file);
        SD_ERROR("Failed to seek file");
        return ESP_FAIL;
    }
    success_size = fwrite(data, 1, size, file);
    if (success_size != size)
    {
        fclose(file);
        SD_ERROR("Failed to write file");
        return ESP_FAIL;
    }
    else
    {
        fclose(file);
        SD_INFO("File written");
    }
    return ESP_OK;
}

/**
 * @brief Read a fixed number of bytes from an SD-card file.
 *
 * @param filename Path of the file to access on the mounted SD card.
 * @param data Buffer that receives the file contents.
 * @param size Number of bytes to transfer.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called when the lesson needs to obtain or process new data.
 */
esp_err_t read_file(const char *filename, void *data, size_t size)
{
    size_t success_size = 0;
    FILE *file = fopen(filename, "rb");
    if (!file)
    {
        SD_ERROR("Failed to open file for reading");
        return ESP_FAIL;
    }
    success_size = fread(data, 1, size, file);
    if (success_size != size)
    {
        fclose(file);
        SD_ERROR("Failed to read file");
        return ESP_FAIL;
    }
    else
    {
        fclose(file);
        SD_INFO("File read success");
    }
    return ESP_OK;
}

/**
 * @brief Determine and report the size of an SD-card file.
 *
 * @param read_filename Path of the source file on the mounted SD card.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called when the lesson needs to obtain or process new data.
 */
esp_err_t read_file_size(const char *read_filename)
{
    size_t read_success_size = 0;
    size_t size = 0;
    FILE *read_file = fopen(read_filename, "rb");
    if (!read_file)
    {
        SD_ERROR("Failed to open file for reading");
        return ESP_FAIL;
    }
    uint8_t buffer[1024];
    while ((read_success_size = fread(buffer, 1, sizeof(buffer), read_file)) > 0)
    {
        size += read_success_size;
    }
    if (ferror(read_file))
    {
        fclose(read_file);
        SD_ERROR("Failed while reading file");
        return ESP_FAIL;
    }
    fclose(read_file);
    SD_INFO("File read success,success size =%zu", size);
    return ESP_OK;
}

/**
 * @brief Copy the contents of one SD-card file into another file.
 *
 * @param read_filename Path of the source file on the mounted SD card.
 * @param write_filename Path of the destination file on the mounted SD card.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called when the lesson needs to obtain or process new data.
 */
esp_err_t read_write_file(const char *read_filename, const char *write_filename)
{
    size_t read_success_size = 0;
    size_t write_success_size = 0;
    size_t size = 0;
    FILE *read_file = fopen(read_filename, "rb");
    if (!read_file)
    {
        SD_ERROR("Failed to open file for reading");
        return ESP_FAIL;
    }
    FILE *write_file = fopen(write_filename, "wb");
    if (!write_file)
    {
        fclose(read_file);
        SD_ERROR("Failed to open file for writing");
        return ESP_FAIL;
    }
    uint8_t buffer[1024];
    while ((read_success_size = fread(buffer, 1, sizeof(buffer), read_file)) > 0)
    {
        write_success_size = fwrite(buffer, 1, read_success_size, write_file);
        if (write_success_size != read_success_size)
        {
            fclose(read_file);
            fclose(write_file);
            SD_ERROR("inconsistent reading and writing of data");
            return ESP_FAIL;
        }
        size += write_success_size;
    }
    if (ferror(read_file))
    {
        fclose(read_file);
        fclose(write_file);
        SD_ERROR("Failed while reading source file");
        return ESP_FAIL;
    }
    fclose(read_file);
    fclose(write_file);
    SD_INFO("File read and write success,success size =%zu", size);
    return ESP_OK;
}

/**
 * @brief Initialize the SDMMC host and mount the card file system.
 *
 * Parameters: None.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called during lesson setup before the related hardware is used.
 */
esp_err_t sd_init()
{
    esp_err_t err = ESP_OK;

    if (ldo3_handle == nullptr) {
        esp_ldo_channel_config_t ldo3_config = {
            .chan_id = 3,
            .voltage_mv = 2500,
        };
        err = esp_ldo_acquire_channel(&ldo3_config, &ldo3_handle);
        if (err != ESP_OK) {
            SD_ERROR("Failed to enable LDO3 (%s)", esp_err_to_name(err));
            return err;
        }
    }

    if (ldo4_handle == nullptr) {
        esp_ldo_channel_config_t ldo4_config = {
            .chan_id = 4,
            .voltage_mv = 3300,
        };
        err = esp_ldo_acquire_channel(&ldo4_config, &ldo4_handle);
        if (err != ESP_OK) {
            SD_ERROR("Failed to enable LDO4 (%s)", esp_err_to_name(err));
            return err;
        }
    }

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        // if SD card file system format is not fat32, mount failed unless ".format_if_mount_failed = true".
        .format_if_mount_failed = false,    
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_host_t host =  SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;

    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.clk = (gpio_num_t)SD_GPIO_MMC_CLK;
    slot_config.cmd = (gpio_num_t)SD_GPIO_MMC_CMD;
    slot_config.d0 = (gpio_num_t)SD_GPIO_MMC_D0;
    slot_config.width = 1; // Single-line SDIO
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    SD_INFO("Mounting filesystem");
    err = esp_vfs_fat_sdmmc_mount(sd_mount_point, &host, &slot_config, &mount_config, &card);
    if (err != ESP_OK) {
        if (err == ESP_FAIL) {
            MAIN_INFO("Failed to mount filesystem. "
                     "If you want the card to be formatted, set the EXAMPLE_FORMAT_IF_MOUNT_FAILED menuconfig option.");
        } else {
            MAIN_INFO("Failed to initialize the card (%s). "
                     "Make sure SD card lines have pull-up resistors in place.", esp_err_to_name(err));
        }
        return err;
    }
    SD_INFO("Filesystem mounted");
    sdmmc_card_print_info(stdout, card);
    return err;
}

/**
 * @brief Print the mounted SD card type, capacity, and usage information.
 *
 * Parameters: None.
 * @return None.
 * @note Called by the lesson workflow when this helper operation is required.
 */
void get_sd_card_info()
{
    sdmmc_card_print_info(stdout, card);
}

/**
 * @brief Format the mounted SD card as FAT after explicit invocation.
 *
 * Parameters: None.
 * @return ESP_OK on success; otherwise an ESP-IDF error code.
 * @note Called by the lesson workflow when this helper operation is required.
 */
esp_err_t format_sd_card()
{
    esp_err_t err = ESP_OK;
    err = esp_vfs_fat_sdcard_format(sd_mount_point, card);
    if (err != ESP_OK)
    {
        SD_ERROR("Failed to format FATFS (%s)", esp_err_to_name(err));
        return err;
    }
    return err;
}

/**
 * @brief Run the SD-card read, write, copy, and information demonstrations in sequence.
 *
 * @param param Unused FreeRTOS task argument.
 * @return None.
 * @note Started once by setup() after the SD card is mounted.
 */
void sd_task(void *param)   
{
    (void)param;
    esp_err_t err = ESP_OK;   // Variable to store function return values (error codes)

    const char *file_hello = SD_MOUNT_POINT "/hello.txt";   // File path for SD card test file
    const char *data = "hello world!";   // Data to be written into the file
    
    // Get SD card information
    get_sd_card_info();   // Print SD card info such as size, type, and speed

    // Let the card settle after mounting before the first file operation.
    vTaskDelay(pdMS_TO_TICKS(1000));
    
    while (1)   // Infinite loop to perform read/write test
    {
        // Write data to file
        err = write_string_file(file_hello, data);   // Write the "hello world!" string to the file
        if (err != ESP_OK)   // Check if writing failed
        {
            MAIN_ERROR("Write file failed");   // Print error message if writing fails
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;   // Continue to next iteration of loop
        }

        vTaskDelay(pdMS_TO_TICKS(200));   // Delay 200ms to allow SD card to complete internal operations

        // Read data from file
        err = read_string_file(file_hello);   // Read the content from the written file
        if (err != ESP_OK)   // Check if reading failed
        {
            MAIN_ERROR("Read file failed");   // Print error message if reading fails
        }
        
        vTaskDelay(pdMS_TO_TICKS(1000));   // Delay 1 second before repeating the test
        MAIN_INFO("SD card test completed");   // Log message indicating test finished successfully
        vTaskDelete(NULL);   // Delete this task after finishing the test
    }
}

/**
 * @brief Mount the SD card and prepare the file-system test environment.
 *
 * Parameters: None.
 * @return None.
 * @note Called during lesson setup before the related hardware is used.
 */
void Init(void)   
{
    esp_err_t err = ESP_OK;   // Variable to store error codes
    
    // Initialize SD card
    err = sd_init();   // Call SD card initialization function
    // Check if initialization failed
    while (ESP_OK != err) { 
        MAIN_ERROR("%s initialization failed [ %s ]", "SD card", esp_err_to_name(err));   // Print module name and error description
        delay (1000);
        err = sd_init();   // Call SD card initialization function
    }
}

/*---------------------------------------------------------------
 * Arduino entry points
 * The Arduino runtime calls setup() once and loop() repeatedly.
 *--------------------------------------------------------------*/
/**
 * @brief Initialize the hardware and services needed to mount the SD card and demonstrate common file operations.
 *
 * Parameters: None.
 * @return None.
 * @note Called once by the Arduino runtime after reset.
 */
void setup() {

    // Initialize the default Serial for debugging (UART0)
    Serial.begin(115200);

    MAIN_INFO("----------SD card test program start----------\r\n");   // Print program start message
    
    // Initialize system
    Init();   // Call initialization function to set up SD card and other components
    
    MAIN_INFO("----------SD card test begin----------\r\n");   // Print message indicating test task has started
    // Create SD card test task
    const BaseType_t task_result = xTaskCreatePinnedToCore(
        sd_task, "sd_task", 4096, NULL, 5, &sd_task_handle, 1
    );
    if (task_result != pdPASS) {
        MAIN_ERROR("Failed to create SD card task");
    }
}

/**
 * @brief Continue the runtime workflow used to mount the SD card and demonstrate common file operations.
 *
 * Parameters: None.
 * @return None.
 * @note Called repeatedly by the Arduino runtime after setup() returns.
 */
void loop() {
  
    delay(1000);
}
