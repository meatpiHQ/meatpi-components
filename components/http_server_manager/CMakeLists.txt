idf_component_register(
    SRCS "http_server_manager.c"
         "http_server_manager_match.c"
         "http_server_manager_route.c"
         "http_server_manager_serve.c"
         "http_server_manager_auth.c"
         "http_server_manager_session.c"
         "http_server_manager_crypto.c"
         "http_server_manager_cred.c"
         "http_server_manager_gate.c"
         "http_server_manager_login.c"
         "http_server_manager_token.c"
         "http_server_manager_token_core.c"
         "http_server_manager_settings.c"
         "http_server_manager_migrate.c"
         "http_server_manager_audit.c"
         "http_server_manager_audit_core.c"
         "http_server_manager_sink.c"
         "http_server_manager_cli.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # esp_http_server is REQUIRES (not PRIV): the public header exposes
    # httpd types (route tables, handles) to every registrant.
    REQUIRES esp_http_server
    # spi_flash: the flash counters of the per-route audit; cmdline_manager:
    # the `http` console command; mbedtls (the SHA-256 of an app token, the
    # PBKDF2 of the admin password), nvs_flash and flash_jobs (the tokens'
    # record and the password's), esp_timer (the sessions' clock)
    PRIV_REQUIRES filesystem log_manager settings_manager esp_app_format
                  spi_flash cmdline_manager mbedtls nvs_flash flash_jobs
                  esp_timer
)
