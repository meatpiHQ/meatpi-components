idf_component_register(
    SRCS "first_setup.c"
         "first_setup_core.c"
         "first_setup_http.c"
         "first_setup_cli.c"
         "first_setup_settings.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # wifi_manager: the factory password; http_server_manager: the two routes
    # and the admin password; settings_manager: the access point's password
    # into wifi_manager's document, and the component's own {cli};
    # led_manager: the patterns;
    # restart_tracker: the mode's one way out; cmdline_manager: `setup`
    PRIV_REQUIRES esp_driver_gpio esp_timer esp_http_server espressif__cjson console
                  wifi_manager http_server_manager settings_manager
                  led_manager restart_tracker cmdline_manager log_manager
                  security_log
)
