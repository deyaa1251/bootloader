# RISC-V Debug Module (rv_dm)

## Overview

![](images/rv_dm.png)

## How to Debug (Quick Start)
The opentitan uses a debugger that is compliant with the RISC-V [RISC-V Debug Specification version 0.13.2](https://github.com/riscv/riscv-debug-spec/raw/4e0bb0fc2d843473db2356623792c6b7603b94d4/riscv-debug-release.pdf) which makes the connection to the openocd and by concequence GDB is seemless.

### Prerequisites
``` 
pip install -r python-requirements.txt
fusesoc --cores-root=. run --target=sim --tool=verilator --setup --build marno:soc:main
```


### Starting a Debug Session
You will need 3 terminals to run the debugger
1- Simulation terminal running: ./build/marno_soc_main_0/sim-verilator/Vtop_verilator -E hello_world.elf 
2- Openocd termical: openocd -f openocd.cfg
3- RISC-V DBG terminal running the actual debug code: riscv32-unknown-elf-gdb hello_world.elf

For that I have created a simple bash script that only takes the .c file and then it does the rest of actually compiling and getting the executable file(ELF) and then you will have 3 terminals created using Tmux the most important one is the GDB terminal




## Supported GDB Commands
I will walk you through breifly example of how to run the supported command on our simulate flash file

### Breakpoints
set _debug_module = 0 // so this line is very important see section decisions
break simulate_flash:316
continue
print/x computed_crc
print/x stored_crc

### Stepping
set _debug_module = 0 
break simulate_flash:316
continue
print/x computed_crc
print/x stored_crc

### Inspection
break simulate_flash.c:306
continue
print/x magic

### Memory
for example if I have my image loaded in the SRAM so I needs to check what is on 0x00110000
x/4xw 0x00110000

### Fault Injection
set magic = 0xDEADBEEF
continue
That should result in Bad magic printed to the UART0.log
---

## Unsupported GDB Commands

### Watchpoints

Watch points aren't supported cause of the CSR
Target comparator doesn't exist
---

## Connection Architecture

### How the Chain Works
GDB -> OPENOCD -> Debug Transport Module -> Debug Module Interface -> Debug Manager

### JTAG DPI

### OpenOCD

### GDB

---

## RTL Integration

### What Was Added

### Reset Domains

### fetch_enable

---

## Known Limitations and Decisions

---

## Testing
