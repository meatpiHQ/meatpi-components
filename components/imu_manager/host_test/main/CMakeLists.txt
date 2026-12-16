# Host test compiles ONLY the pure layers: the activity state machine
# (time injected), the settings migration (cJSON only), the live data's
# arithmetic and frames (against the simulated car of car_sim.c), and the pure
# files of the shaker firmware (../shaker: the effect table, the program's
# schedule and the command line's grammar).
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")
set(shaker_dir "${comp_dir}/shaker/main")

idf_component_register(
    SRCS "test_main.c"
         "test_shaker.c"
         "test_car.c"
         "car_sim.c"
         "test_frame.c"
         "${comp_dir}/imu_manager_policy.c"
         "${comp_dir}/imu_manager_migrate.c"
         "${comp_dir}/imu_manager_car.c"
         "${comp_dir}/imu_manager_frame.c"
         "${shaker_dir}/shaker_cmd.c"
         "${shaker_dir}/shaker_prog.c"
         "${shaker_dir}/tm6605_effects.c"
    INCLUDE_DIRS "${comp_dir}/include" "${comp_dir}" "${shaker_dir}"
    REQUIRES unity
)

# sqrtf() and its like, on the linux target in a library of their own
target_link_libraries(${COMPONENT_LIB} PUBLIC m)
