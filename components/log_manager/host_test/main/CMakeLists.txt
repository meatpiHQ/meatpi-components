# Host test compiles ONLY the pure cores (the ring, the line matcher, the
# flush's question, which is in the private header): no
# esp_cache/FreeRTOS needed.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_ring.c"
         "test_mute.c"
         "test_flush.c"
         "${comp_dir}/log_manager_ring.c"
         "${comp_dir}/log_manager_mute.c"
    INCLUDE_DIRS "${comp_dir}"
    REQUIRES unity
)
