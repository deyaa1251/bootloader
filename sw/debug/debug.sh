#!/bin/bash

set -e
SIM=./build/marno_soc_main_0/sim-verilator/Vtop_verilator
ELF=$1
CYCLES=${2:-10000000}

C_NAME="${ELF%.*}"


pkill -f Vtop_verilator 2>/dev/null || true
pkill -f "openocd -f openocd.cfg" 2>/dev/null || true
pkill -f tmux 2>/dev/null || true
sleep 0.3

echo "[1/4] Building the ELF.."
bash sw/build.sh debug ${C_NAME}.c
echo "[2/4] Starting simulation..."
$SIM -E $C_NAME.elf -c $CYCLES > sim.log 2>&1 &
echo "[3/4] Waiting for JTAG socket..."
sleep 3
echo "[4/4] Starting OpenOCD..."
openocd -f openocd.cfg > openocd.log 2>&1 &
sleep 3
echo "ready!"


tmux new-session -d -s debug \; \
    send-keys "tail -f sim.log" Enter \; \
    split-window -v \; \
    send-keys "tail -f openocd.log" Enter \; \
    split-window -h \; \
    send-keys "riscv32-unknown-elf-gdb $C_NAME.elf -ex 'target extended-remote :3333'" Enter \; \
    attach-session -t debug