idf_component_register(
    SRCS "i2c_bus.c"
    INCLUDE_DIRS "include"
    # HAL: owns the one shared I2C master bus; peripheral managers attach
    # devices via i2c_bus_add_device (never create a bus themselves).
    # REQUIRES (public): the header exposes i2c_master handle types.
    REQUIRES esp_driver_i2c
    # dev_status_manager: the fault code i2c_bus_stuck (a line held low);
    # esp_driver_gpio: the two lines are read as plain pins for that check.
    PRIV_REQUIRES log_manager dev_status_manager esp_driver_gpio
)
