idf_component_register(
    SRCS "shaker_main.c"
         "shaker_console.c"
         "shaker_exec.c"
         "shaker_player.c"
         "shaker_cmd.c"
         "shaker_prog.c"
         "tm6605.c"
         "tm6605_effects.c"
    INCLUDE_DIRS "."
    # shaker_cmd.c, shaker_prog.c and tm6605_effects.c are pure (no IDF
    # call): the host suite of imu_manager compiles them as they are.
    # vfs: usb_serial_jtag_vfs.h includes esp_vfs.h without naming it
    PRIV_REQUIRES esp_driver_i2c esp_driver_gpio esp_driver_usb_serial_jtag vfs
                  esp_timer esp_hw_support esp_system
)
