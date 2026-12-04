idf_component_register(
    SRCS "socket_manager.c"
         "socket_manager_settings.c"
         "socket_manager_net.c"
         "socket_manager_sock.c"
         "socket_manager_tx.c"
         "socket_manager_pace.c"
         "socket_manager_policy.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # Public header exposes only esp_err/FreeRTOS queue types -> all private.
    # cJSON comes from the managed espressif/cjson dep (idf_component.yml).
    # tx_backlog: a client's send backlog (the ring, the pool, the push).
    # net_origin: where a connection or a datagram came from (allow_lan).
    PRIV_REQUIRES lwip settings_manager log_manager esp_timer tx_backlog
                  net_origin
)
