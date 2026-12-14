idf_component_register(
    SRCS "test_imu_main.c"
    REQUIRES imu_manager i2c_bus dev_status_manager settings_manager
             filesystem log_manager flash_jobs nvs_flash esp_driver_gpio
             esp_driver_i2c esp_timer
)
