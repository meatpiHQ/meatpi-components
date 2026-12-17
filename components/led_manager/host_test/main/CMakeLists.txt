# Host test compiles ONLY the pure arbitration policy and the status table:
# no I2C, no RTOS.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_status.c"
         "test_bright.c"
         "${comp_dir}/led_manager_policy.c"
         "${comp_dir}/led_manager_status_core.c"
         "${comp_dir}/led_manager_bright_core.c"
    INCLUDE_DIRS "${comp_dir}/include" "${comp_dir}"
    REQUIRES unity
)
