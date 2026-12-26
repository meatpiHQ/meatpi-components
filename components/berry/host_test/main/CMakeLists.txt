# The vendored Berry VM itself (src/ + the default port), with a plain
# malloc port in place of the PSRAM one. Its builtins stay a const table,
# as on the device: a store into one faults here too.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")
file(GLOB BERRY_SRCS "${comp_dir}/src/*.c")

idf_component_register(
    SRCS "test_main.c"
         ${BERRY_SRCS}
         "${comp_dir}/default/be_port.c"
         "${comp_dir}/default/be_modtab.c"
    INCLUDE_DIRS "${comp_dir}/src" "${comp_dir}/default"
                 "${comp_dir}/generate"
    REQUIRES unity
)
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-error=all -Wno-error=extra -Wno-error=unused-function
    -Wno-error=sign-compare -Wno-error=char-subscripts -Wno-format
    -fsanitize=address -fno-omit-frame-pointer
)
target_link_libraries(${COMPONENT_LIB} INTERFACE -fsanitize=address m)
