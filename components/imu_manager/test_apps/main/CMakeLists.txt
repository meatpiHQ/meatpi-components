idf_component_register(
    SRCS "test_imu_main.c" "test_imu_live.c"
    # the settings record of the component: live data is switched on in RAM
    PRIV_INCLUDE_DIRS "../.."
    REQUIRES imu_manager i2c_bus dev_status_manager settings_manager
             filesystem log_manager flash_jobs nvs_flash esp_driver_gpio
             esp_driver_i2c esp_timer
)
