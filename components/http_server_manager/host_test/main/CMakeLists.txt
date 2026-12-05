# Host test compiles ONLY the pure logic, so it needs neither a running httpd
# nor VFS and runs on the linux target. esp_http_server types come from the
# real component headers; the route matching (http_server_manager_route.c)
# also links two of its pure functions, httpd_uri_match_wildcard() and
# http_parser_parse_url(), the same ones the server itself matches with.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_match.c"
         "test_auth.c"
         "test_session.c"
         "test_crypto.c"
         "test_migrate.c"
         "test_audit.c"
         "test_token.c"
         "test_route.c"
         "test_tls.c"
         "${comp_dir}/http_server_manager_match.c"
         "${comp_dir}/http_server_manager_route.c"
         "${comp_dir}/http_server_manager_auth.c"
         "${comp_dir}/http_server_manager_session.c"
         "${comp_dir}/http_server_manager_crypto.c"
         "${comp_dir}/http_server_manager_migrate.c"
         "${comp_dir}/http_server_manager_token_core.c"
         "${comp_dir}/http_server_manager_audit_core.c"
         "${comp_dir}/http_server_manager_tls_core.c"
    INCLUDE_DIRS "${comp_dir}/include" "${comp_dir}"
    # mbedtls: the PSA calls of http_server_manager_crypto.c, against the
    # published vectors. cJSON (the settings document of
    # http_server_manager_migrate.c) comes from the espressif/cjson managed
    # dep (idf_component.yml); IDF v6 dropped the bundled `json` component.
    REQUIRES unity esp_http_server http_parser mbedtls
)
