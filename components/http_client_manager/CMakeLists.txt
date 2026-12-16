idf_component_register(
    SRCS "http_client_manager.c"
         "http_client_manager_request.c"
         "http_client_manager_keep.c"
         "http_client_manager_keep_core.c"
         "http_client_manager_events.c"
         "http_client_manager_auth.c"
         "http_client_manager_conn.c"
         "http_client_manager_fail.c"
         "http_client_manager_download.c"
         "http_client_manager_upload.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # Service: the one way components do HTTP-client work. Per-request
    # client instances on the caller's task (thread-safe by isolation) +
    # a concurrency limiter; TLS via cert_manager sets like mqtt. esp_netif
    # and lwip: is a connection that was kept open still good.
    PRIV_REQUIRES event_manager esp_http_client esp-tls mbedtls cert_manager
                  filesystem log_manager dev_status_manager esp_netif
                  esp_timer lwip
)
