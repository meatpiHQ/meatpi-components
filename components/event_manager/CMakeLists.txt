idf_component_register(
    SRCS "event_manager.c"
         "event_manager_settings.c"
         "event_manager_registry.c"
         "event_manager_rules.c"
         "event_manager_eval.c"
         "event_manager_recheck.c"
         "event_manager_template.c"
         "event_manager_defer.c"
         "event_manager_asleep.c"
         "event_manager_http.c"
         "event_manager_status_core.c"
         "event_manager_status.c"
         "event_manager_whenx.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # The automation engine: registries + rules + dispatcher. Depends on
    # settings/log/esp_timer/cJSON ONLY (§9 layering): every component
    # with events/actions points AT it via its own <comp>_events.c.
    REQUIRES espressif__cjson
    # esp_mm: the store of actions kept for a wake lies in PSRAM .noinit and
    # is synced out after every change (event_manager_asleep.c).
    PRIV_REQUIRES settings_manager log_manager esp_timer esp_mm
                  http_server_manager esp_http_server
)
