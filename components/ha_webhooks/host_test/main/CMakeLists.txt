# Host test compiles ONLY the pure rules: the registration object, the
# revision and the push reply (ha_webhooks_reg.c: strings and cJSON, no IDF
# glue), and when the next push goes out (ha_webhooks_pace.c).
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_pace.c"
         "${comp_dir}/ha_webhooks_reg.c"
         "${comp_dir}/ha_webhooks_pace.c"
    INCLUDE_DIRS "${comp_dir}"
    REQUIRES unity
)
