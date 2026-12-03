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
         "test_audit.c"
         "test_token.c"
         "test_route.c"
         "${comp_dir}/http_server_manager_match.c"
         "${comp_dir}/http_server_manager_route.c"
         "${comp_dir}/http_server_manager_auth.c"
         "${comp_dir}/http_server_manager_token_core.c"
         "${comp_dir}/http_server_manager_audit_core.c"
    INCLUDE_DIRS "${comp_dir}/include" "${comp_dir}"
    REQUIRES unity esp_http_server http_parser
)
