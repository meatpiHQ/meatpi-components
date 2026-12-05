# Host test compiles ONLY the pure session state machine (flash ops are
# injected recorders) and the image signature check with its PSA primitives
# (mbedtls builds for the linux target): no esp_ota, so it runs on the host.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_session.c"
         "test_session_sig.c"
         "test_sig.c"
         "${comp_dir}/ota_session.c"
         "${comp_dir}/ota_sig.c"
         "${comp_dir}/ota_sig_psa.c"
    INCLUDE_DIRS "${comp_dir}/include" "${comp_dir}"
    REQUIRES unity mbedtls
)

# The linux target's link names every library once, in dependency order, and
# tf-psa-crypto (the last of mbedtls's three) calls back into the two before
# it: mbedtls_ms_time() of the port and the port's allocator. Nothing else in
# this small program has pulled those objects by then, so the link ends with
# "undefined reference". Asking for the three symbols by name pulls them when
# their library is read. (A suite that also links esp_http_server gets the
# libraries a second time through that component and does not need this.)
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-u mbedtls_ms_time" "-u esp_mbedtls_mem_calloc" "-u esp_mbedtls_mem_free")
