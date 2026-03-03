#!/bin/bash
# Usage: bash sw/build.sh        → production build
#        bash sw/build.sh debug  → debug build (enables _debug_wait spin loop)

set -e

if [ "$1" = "debug" ]; then
    FLAGS="-DDEBUG"
    echo "Building DEBUG ELF..."
else
    FLAGS=""
    echo "Building PRODUCTION ELF..."
fi

FILE=$2
FILE_NAME="${FILE%.c}"
riscv32-unknown-elf-gcc -march=rv32imc -mabi=ilp32 -static -mcmodel=medany -Wall -g -fvisibility=hidden -ffreestanding $FLAGS -c sw/${FILE_NAME}.c
riscv32-unknown-elf-gcc -march=rv32imc -mabi=ilp32 -static -mcmodel=medany -Wall -g -fvisibility=hidden -ffreestanding -c sw/boot.S
riscv32-unknown-elf-gcc -march=rv32imc -mabi=ilp32 -static -mcmodel=medany -nostdlib -nostartfiles -Tsw/link.ld boot.o ${FILE_NAME}.o -o ${FILE_NAME}.elf
