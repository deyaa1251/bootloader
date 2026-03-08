set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR riscv32)

# Check environment variable first
if(DEFINED ENV{RISCV_TOOLCHAIN_PATH})
    set(RISCV_TOOLCHAIN_PATH "$ENV{RISCV_TOOLCHAIN_PATH}")
else()
    message(
    FATAL_ERROR "RISC-V toolchain not found. Please set the environment variable RISCV_TOOLCHAIN_PATH to the path of your RISC-V toolchain."
    )
endif()

set(CMAKE_C_COMPILER ${RISCV_TOOLCHAIN_PATH}/bin/riscv32-unknown-elf-gcc)
set(CMAKE_CXX_COMPILER ${RISCV_TOOLCHAIN_PATH}/bin/riscv32-unknown-elf-g++)

# GDB debugger
find_program(CMAKE_GDB 
    NAMES riscv32-unknown-elf-gdb gdb
    HINTS ${RISCV_TOOLCHAIN_PATH}/bin
    DOC "GDB debugger for RISC-V"
    CACHE FILEPATH "GDB debugger location"
)

if(NOT CMAKE_GDB)
    message(WARNING "GDB not found. Debug target will not be available.")
endif()