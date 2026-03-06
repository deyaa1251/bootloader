cmake_minimum_required(VERSION 3.28)
project(vtx_bootloader)

set(CMAKE_EXECUTABLE_SUFFIX ".elf")

# Set the build type to Debug by default
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

add_executable(simulate_flash)
target_sources(simulate_flash PRIVATE
    simulate_flash.c
    boot.S
)
target_compile_options(simulate_flash PRIVATE $<$<CONFIG:Debug>:-g -O0 -DDEBUG>)
target_link_options(simulate_flash PRIVATE -T${CMAKE_CURRENT_SOURCE_DIR}/link.ld -mcmodel=medany -nostdlib -nostartfiles)

add_subdirectory(image)