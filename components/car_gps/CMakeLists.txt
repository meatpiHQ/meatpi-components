idf_component_register(
    SRCS "car_gps.c"
         "car_gps_core.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # esp_timer: the fix's age; log_manager: the log descriptor
    PRIV_REQUIRES esp_timer log_manager
)
