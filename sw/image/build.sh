#!/bin/bash
set -e

# Step 1: Compile
riscv32-unknown-elf-gcc -march=rv32imc -mabi=ilp32 -static -mcmodel=medany -Wall -g -fvisibility=hidden -ffreestanding -c sw/image/boot.S -o boot_img.o
riscv32-unknown-elf-gcc -march=rv32imc -mabi=ilp32 -static -mcmodel=medany -Wall -g -fvisibility=hidden -ffreestanding -c sw/image/uart.c -o uart.o

# Step 2: Link
riscv32-unknown-elf-gcc -march=rv32imc -mabi=ilp32 -static -mcmodel=medany -nostdlib -nostartfiles -Tsw/image/link.ld boot_img.o uart.o -o uart.elf

# Step 3: Extract raw binary
riscv32-unknown-elf-objcopy -O binary uart.elf uart.bin

# Step 4: Build firmware.hex with magic + size + crc32 header
python3 sw/image/mkflash.py uart.bin firmware.hex
