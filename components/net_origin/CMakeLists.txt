idf_component_register(
    SRCS "net_origin.c"
         "net_origin_core.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # esp_netif: the two local links (their address, mask, state and the
    # stack's interface number); lwip: the socket calls; esp_timer: the age
    # of the kept interface numbers
    PRIV_REQUIRES esp_netif lwip esp_timer
)
