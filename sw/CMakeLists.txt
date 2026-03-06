cmake_minimum_required(VERSION 3.28)
project(vtx_bootloader)
add_executable(simulate_flash)
target_sources(simulate_flash PRIVATE
    simulate_flash.c
    boot.S
)
target_link_options(simulate_flash PRIVATE -T${CMAKE_CURRENT_SOURCE_DIR}/link.ld -mcmodel=medany -nostdlib -nostartfiles)     