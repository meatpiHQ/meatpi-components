idf_component_register(
    SRCS "security_log.c"
         "security_log_core.c"
         "security_log_http.c"
         "security_log_cli.c"
         "security_log_settings.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # The two files of /data written whole (filesystem), the number of this
    # start and the pre-restart hook (restart_tracker), whether the clock was
    # set (rtc_manager), the route (http_server_manager, esp_http_server),
    # the console command (cmdline_manager, console), the `cli` setting
    # (settings_manager), the uptime (esp_timer). cJSON comes from the
    # managed espressif/cjson dependency (idf_component.yml).
    PRIV_REQUIRES filesystem restart_tracker rtc_manager http_server_manager
                  esp_http_server cmdline_manager console settings_manager
                  log_manager esp_timer
)
