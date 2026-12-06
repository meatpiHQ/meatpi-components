# The pure half only: the stored record, the ring, the fold of a repeat, the
# file image, the merge, the names. No queue, no task, no filesystem.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_more.c"
         "test_reader.c"
         "${comp_dir}/security_log_core.c"
    INCLUDE_DIRS "${comp_dir}" "${comp_dir}/include"
    REQUIRES unity
)
