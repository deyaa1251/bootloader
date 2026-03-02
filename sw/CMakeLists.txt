cmake_minimum_required(VERSION 3.28)
project(vtx_bootloader)
add_executable(simulate_flash)
target_sources(simulate_flash PRIVATE
    simulate_flash.c
    boot.S
)