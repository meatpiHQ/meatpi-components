# Host test compiles ONLY the pure helpers (auth/url, why a request failed,
# the rules of a connection that stays open): no esp_http_client, no esp-tls.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_keep.c"
         "${comp_dir}/http_client_manager_auth.c"
         "${comp_dir}/http_client_manager_fail.c"
         "${comp_dir}/http_client_manager_keep_core.c"
    INCLUDE_DIRS "${comp_dir}/include" "${comp_dir}"
    REQUIRES unity
)
