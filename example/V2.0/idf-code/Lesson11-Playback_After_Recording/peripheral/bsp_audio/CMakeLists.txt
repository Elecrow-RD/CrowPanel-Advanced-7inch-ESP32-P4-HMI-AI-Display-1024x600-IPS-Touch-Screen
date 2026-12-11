idf_component_register(SRCS "bsp_audio.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_i2s)
