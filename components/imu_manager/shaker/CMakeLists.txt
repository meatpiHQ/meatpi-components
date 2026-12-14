# imu_shaker: the bench instrument that shakes a unit's motion sensor.
# A Seeed XIAO ESP32-S3 with a TM6605 haptic driver and an LRA motor,
# driven by a command line on the board's USB port (README.md).
#
# Not a test app on the product: it is the firmware of another board, so
# it has its own configuration and the default partition table.
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(imu_shaker)
