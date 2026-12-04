# esp32sun: Sun's SPARCstation 1 (sun4c) on the M5Stack Tab5 only (target
# esp32p4: idf.py -B build-tab5 -DIDF_TARGET=esp32p4
# -DSDKCONFIG=build-tab5/sdkconfig ...). The user's order: the SPARC
# emulator on the Tab5 first, sdlsun (SDL 3, ../sdlsun) after.
cmake_minimum_required(VERSION 3.16)

# The shared board runtime: ../esp32emu
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../esp32emu/components")

# The Tab5: the board's settings from ../esp32emu after this project's
if(IDF_TARGET STREQUAL "esp32p4" OR "$ENV{IDF_TARGET}" STREQUAL "esp32p4")
    set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults"
                           "${CMAKE_CURRENT_LIST_DIR}/../esp32emu/boards/m5stack_tab5/sdkconfig.defaults")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
if(NOT IDF_TARGET STREQUAL "esp32p4")
    message(FATAL_ERROR "esp32sun runs on the M5Stack Tab5 only: "
        "idf.py -B build-tab5 -DIDF_TARGET=esp32p4 -DSDKCONFIG=build-tab5/sdkconfig build.")
endif()
idf_build_set_property(MINIMAL_BUILD ON)
# its own components (the BSP, esp_hosted, ...): its own lock file
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/dependencies.lock.esp32p4")
project(esp32sun)

# The boot PROM (Sun's, not in git: roms/README.md) goes to its partition on
# "idf.py flash"
set(prom_image "${CMAKE_SOURCE_DIR}/roms/ss1v29.rom")
if(NOT EXISTS "${prom_image}")
    set(prom_image "${CMAKE_SOURCE_DIR}/roms/SS1V29.ROM")
endif()
if(EXISTS "${prom_image}")
    esptool_py_flash_to_partition(flash "prom_ss1" "${prom_image}")
endif()
