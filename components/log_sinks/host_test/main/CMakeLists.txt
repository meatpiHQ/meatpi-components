# Compiles ONLY the pure parts (ring + batcher + rotation planner, and the
# settings migration): no lwip/FreeRTOS/VFS needed on the linux target.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_migrate.c"
         "${comp_dir}/log_sinks_core.c"
         "${comp_dir}/log_sinks_migrate.c"
    INCLUDE_DIRS "${comp_dir}"
    # cJSON (the settings document of log_sinks_migrate.c) comes from the
    # espressif/cjson managed dep (idf_component.yml); IDF v6 dropped the
    # bundled `json` component.
    REQUIRES unity
)
