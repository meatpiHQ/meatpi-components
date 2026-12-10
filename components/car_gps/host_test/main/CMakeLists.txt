# Host test compiles ONLY the pure core: no RTOS, no timer, so it runs on
# the linux target. The expression parser (pure as well) evaluates the
# GMLAN recipe's expressions (2026-12-02).
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "${comp_dir}/car_gps_core.c"
         "${comp_dir}/../expression_parser/expression_parser.c"
    INCLUDE_DIRS "${comp_dir}/include" "${comp_dir}"
                 "${comp_dir}/../expression_parser/include"
    REQUIRES unity
)
