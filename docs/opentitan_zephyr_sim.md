# OpenTitan Earl Grey — Zephyr Simulation Bringup

## Overview

This document is a complete record of how we brought up Zephyr RTOS on the OpenTitan Earl Grey Verilator simulation from scratch, including every bug found, its root cause, and the exact fix applied. The goal is that anyone reading this can reproduce the full setup and understand why every decision was made.

---

## The Stack

```
Zephyr hello_world application
        ↓
Zephyr kernel + opentitan_earlgrey board support
        ↓
OpenTitan Earl Grey RTL (Ibex RV32IMC + all peripherals)
        ↓
Verilator cycle-accurate simulation
        ↓
Bazel build system + FuseSoC IP resolver
```

The key insight: OpenTitan is not a bare-metal target. It boots through a ROM first (the test_rom), which validates a manifest header in flash before jumping to your code. Zephyr's `opentitan_earlgrey` board support handles the manifest generation automatically.

---

## Part 1 — Environment Setup

### 1.1 Verilator 4.210

OpenTitan's Bazel build hard-pins to Verilator 4.210. Any other version is rejected. Build it from source:

```bash
cd ~/verilator
git checkout v4.210
git log --oneline -1   # must show: 8e2ba6a00 (HEAD, tag: v4.210) Version bump
```

**Bug encountered during build**: Verilator 4.210 was written when GCC would implicitly pull in `<memory>` through other standard headers. GCC 14 on Arch Linux no longer does this. The build fails with:

```
../V3Const.cpp:244:22: error: 'unique_ptr' is not a member of 'std'
note: 'std::unique_ptr' is defined in header '<memory>'
```

**Fix**: Add the missing include manually before building:

```bash
# Edit src/V3Const.cpp — add #include <memory> after #include <algorithm>
# Then build:
make clean && autoconf
./configure --prefix=/tools/verilator/4.210
make -j$(nproc) && sudo make install
```

**Version switching**: Installing to a versioned prefix means you can switch between Verilator versions by swapping PATH:

```bash
export PATH=/tools/verilator/4.210/bin:$PATH   # for OpenTitan
export PATH=/usr/bin:$PATH                      # for your own SoC sim
verilator --version                             # verify before building
```

### 1.2 OpenTitan Repository

The OpenTitan repo is at `/home/omen/opentitan`. It is on tip-of-tree main. Verify:

```bash
cd /home/omen/opentitan
git log --oneline -1
```

### 1.3 Zephyr Repository

Located at `/home/omen/zephyrproject2/zephyr`. The `opentitan_earlgrey` board is at `boards/lowrisc/opentitan_earlgrey/`. The SoC files are at `soc/lowrisc/opentitan/`.

---

## Part 2 — Building the OpenTitan Verilator Simulation

Bazel manages the entire RTL build including FuseSoC IP resolution, Verilator compilation, and test ROM generation. All targets follow the pattern `//path/to/package:target_name`.

### 2.1 Build the RTL simulation binary

```bash
cd /home/omen/opentitan
export PATH=/tools/verilator/4.210/bin:$PATH

bazel build //hw:verilator
```

**What this does**:
1. Bazel invokes FuseSoC to resolve all OpenTitan IP cores and generate a combined SystemVerilog file
2. Verilator compiles the combined RTL into a C++ simulation binary
3. The binary is linked and placed at:

```
bazel-bin/hw/build.verilator_real/
  lowrisc_dv_top_earlgrey_chip_verilator_sim_0.1/
  sim-verilator/Vchip_sim_tb
```

**Time**: ~30–60 minutes first build. Subsequent builds are cached unless RTL changes.

**Note**: `//hw/top_earlgrey:sim_verilator` is NOT the sim binary — it is a Bazel rule that wraps opentitantool around the binary. The actual executable comes from `//hw:verilator`.

### 2.2 Build the test ROM

```bash
bazel build //sw/device/lib/testing/test_rom:test_rom_sim_verilator
```

Output:
```
bazel-bin/sw/device/lib/testing/test_rom/test_rom_sim_verilator.39.scr.vmem
```

The test ROM boots before Zephyr. It validates the Zephyr ELF manifest header and jumps to flash. Without this, the simulation has no ROM and cannot boot.

### 2.3 Build the OTP image

```bash
bazel build //hw/top_earlgrey/data/otp:img_rma
```

Output:
```
bazel-bin/hw/top_earlgrey/data/otp/img_rma.24.vmem
```

The OTP image sets the chip lifecycle state to RMA (Return Merchandise Authorization), which enables debug access and is the standard state for simulation.

**Note**: The target is `//hw/top_earlgrey/data/otp:img_rma`, NOT `//hw/ip/otp_ctrl/data:img_rma` — that path has no BUILD file and will error.

### 2.4 Verify available memory regions

The simulation binary self-describes its memory map:

```bash
./bazel-bin/hw/build.verilator_real/lowrisc_dv_top_earlgrey_chip_verilator_sim_0.1/sim-verilator/Vchip_sim_tb --meminit=list
```

Expected output:
```
Registered memory regions:
    'flash0' (64bits) at ... (LMA range [0x20000000, 0x2007ffff])
    'flash1' (64bits) at ... (LMA range [0x20080000, 0x200fffff])
    'otp'    (32bits) at ... (LMA range [0x40000000, 0x40003fff])
    'ram'    (32bits) at ... (LMA range [0x10000000, 0x1001ffff])
    'rom0'   (32bits) at ... (LMA range [0x8000, 0xffff])
```

The region names are `rom0`, `flash0`, `otp` — NOT `rom`, `flash`. Using the wrong name produces `ERROR: 'rom' is not the name of a known memory region`.

---

## Part 3 — Building Zephyr for OpenTitan Earl Grey

### 3.1 Standard build command

```bash
cd /home/omen/zephyrproject2/zephyr
west build -b opentitan_earlgrey samples/hello_world -d build_ot_hello
```

This produces `build_ot_hello/zephyr/zephyr.elf`.

---

## Part 4 — Running the Simulation (First Attempt)

### 4.1 Run command

```bash
cd /home/omen/opentitan

SIM=./bazel-bin/hw/build.verilator_real/lowrisc_dv_top_earlgrey_chip_verilator_sim_0.1/sim-verilator/Vchip_sim_tb
ROM=bazel-bin/sw/device/lib/testing/test_rom/test_rom_sim_verilator.39.scr.vmem
OTP=bazel-bin/hw/top_earlgrey/data/otp/img_rma.24.vmem
ELF=/home/omen/zephyrproject2/zephyr/build_ot_hello/zephyr/zephyr.elf

$SIM --meminit=rom0,$ROM --meminit=otp,$OTP --meminit=flash0,$ELF
```

### 4.2 Sim interfaces created at startup

| Interface | Path | Usage |
|---|---|---|
| UART0 log | `uart0.log` | All UART output written here |
| UART0 PTY | `/dev/pts/X` | Interactive terminal: `screen /dev/pts/X` |
| GPIO read | `gpio0-read` | Read pin states |
| GPIO write | `gpio0-write` | Drive pins |
| SPI log | `spi0.log` | SPI monitor |
| JTAG | `localhost:44853` | OpenOCD connection |
| Ibex trace | `trace_core_00000000.log` | Instruction-level trace |

### 4.3 First result

```bash
cat uart0.log
```
```
I00001 test_rom.c:190] kChipInfo: scm_revision=54697461
```

The ROM printed one line then stopped. It never printed "jumping to flash". This means the ROM rejected the Zephyr manifest or Zephyr crashed immediately on entry.

The Ibex trace showed an infinite loop at `0x20002302`:
```
c.j 20002302
```

Disassembly of that address:
```
20002302: j 20002302 <arch_system_halt+0x4>
```

Zephyr hit `arch_system_halt` — a fatal kernel error — before producing any UART output.

---

## Part 5 — Bug 1: Missing Pinmux Board Init

### 5.1 Diagnosis

The trace showed the crash happened at `arch_system_halt`. Looking further back in the trace, `mcause=7` (store/AMO access fault) fired. `mepc=0x200019c4` is where the fault occurred.

Disassembly of the fault address:
```
200019c4: sw a4,0(a5)   # a5 = 0x40100210
```

This is inside `soc_early_init_hook`. The code was trying to write to `0x40100210` — which (spoiler for Bug 2) turned out to be a wrong address. But first we noticed something more fundamental: no UART output at all, which means pinmux was never configured.

### 5.2 Root cause

The `opentitan_earlgrey` board directory contained no `board.c` file and no `CMakeLists.txt`. In Zephyr, the board C file is where early hardware initialization runs before drivers start. Without it, the pinmux is never touched.

OpenTitan requires the pinmux to be programmed to route peripheral signals to physical MIO pads. UART0 TX and RX are muxed signals — they are not connected to any pad by default. Without pinmux configuration, the UART driver can write to UART registers all day and no bits will ever reach the PTY.

### 5.3 Finding the correct pinmux values

The pinmux constants were found by reading the OpenTitan source:

**Base address**: `hw/top_earlgrey/sw/autogen/top_earlgrey.h`
```c
#define TOP_EARLGREY_PINMUX_AON_BASE_ADDR 0x40460000u
```

**Register offsets**: `bazel-bin/hw/top/pinmux_regs.h` (built with `bazel build //hw/top:pinmux_c_regs`)
```c
#define PINMUX_MIO_PERIPH_INSEL_0_REG_OFFSET 0xe8
#define PINMUX_MIO_OUTSEL_0_REG_OFFSET       0x288
```

**UART0 pin assignments**: `hw/top_earlgrey/sw/autogen/top_earlgrey.h` + `sw/device/silicon_creator/lib/drivers/pinmux.c`
```c
// UART0 RX: peripheral input 42, connected via insel 27 (IOC3)
kTopEarlgreyPinmuxPeripheralInUart0Rx = 42
kTopEarlgreyPinmuxInselIoc3 = 27

// UART0 TX: MIO output pad 26 (IOC4), driven by outsel 45
kTopEarlgreyPinmuxMioOutIoc4 = 26
kTopEarlgreyPinmuxOutselUart0Tx = 45
```

### 5.4 The fix

Create `boards/lowrisc/opentitan_earlgrey/CMakeLists.txt`:
```cmake
zephyr_sources(opentitan_earlgrey.c)
```

Create `boards/lowrisc/opentitan_earlgrey/opentitan_earlgrey.c`:
```c
/*
 * Copyright (c) 2024 The Fifth Semiconductor
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/init.h>
#include <zephyr/arch/cpu.h>

/* PINMUX_AON base: TOP_EARLGREY_PINMUX_AON_BASE_ADDR */
#define PINMUX_BASE           0x40460000u
/* MIO_PERIPH_INSEL_0 offset: pinmux.hjson */
#define PERIPH_INSEL_0_OFFSET 0x00e8u
/* MIO_OUTSEL_0 offset: pinmux.hjson */
#define MIO_OUTSEL_0_OFFSET   0x0288u

/* UART0 RX: periph_in[42] = insel 27 (IOC3) */
#define UART0_RX_PERIPH_IDX   42u
#define UART0_RX_INSEL        27u
/* UART0 TX: mio_out[26] (IOC4) = outsel 45 (Uart0Tx) */
#define UART0_TX_MIO_IDX      26u
#define UART0_TX_OUTSEL       45u

static int opentitan_pinmux_init(void)
{
    sys_write32(UART0_RX_INSEL,
                PINMUX_BASE + PERIPH_INSEL_0_OFFSET + UART0_RX_PERIPH_IDX * 4u);
    sys_write32(UART0_TX_OUTSEL,
                PINMUX_BASE + MIO_OUTSEL_0_OFFSET + UART0_TX_MIO_IDX * 4u);
    return 0;
}

SYS_INIT(opentitan_pinmux_init, PRE_KERNEL_1, 0);
```

`PRE_KERNEL_1` priority 0 ensures this runs before any driver initializes, which is required because the UART driver starts sending during `POST_KERNEL` init.

---

## Part 6 — Bug 2: Wrong RV_TIMER_BASE Address

### 6.1 Diagnosis

After adding pinmux init and rebuilding, the simulation still crashed silently. The trace now showed `mcause=7` (store/AMO access fault) at `mepc=0x200019c4`.

```
200019b4: lui  a5, 0x40100
200019b8: addi a3, a5, 276    # a3 = 0x40100114
200019bc: li   a4, 1
200019be: sw   a4, 0(a3)      # write to 0x40100114 — succeeds
200019c0: addi a5, a5, 528    # a5 = 0x40100210
200019c4: sw   a4, 0(a5)      # write to 0x40100210 — FAULTS
```

The function at this address is `soc_early_init_hook` in `soc/lowrisc/opentitan/soc.c`. It was computing:

```
0x40100110 + 0x004 = 0x40100114   (RV_TIMER_CTRL)
0x40100110 + 0x100 = 0x40100210   (RV_TIMER_INTR_ENABLE) ← fault
```

### 6.2 Root cause

`soc.c` defines:
```c
#define RV_TIMER_BASE (DT_REG_ADDR(DT_NODELABEL(mtimer)))
```

The `riscv,machine-timer` DTS node is defined as:
```dts
mtimer: timer@40100110 {
    compatible = "riscv,machine-timer";
    reg = <0x40100110 0x8>, <0x40100118 0x8>;
```

`DT_REG_ADDR` returns the first value in `reg`, which is `0x40100110` — the address of the `mtime` register. This is correct for the timer driver which needs to read/write mtime directly. But `soc.c` is NOT the timer driver — it is initializing the rv_timer **peripheral** and needs the peripheral base address `0x40100000`.

By adding `CTRL` offset `0x004` and `INTR_ENABLE` offset `0x100` to `0x40100110` instead of `0x40100000`, the writes land at `0x40100114` and `0x40100210` — both outside the valid register space, causing a store access fault.

**When was this introduced?** Commit `8dc3f856229` (Feb 2024, HWMv2 port):
```
+#define RV_TIMER_BASE (DT_REG_ADDR(DT_NODELABEL(mtimer)))
```

This bug has existed undetected since February 2024 because nobody ran the board on full RTL simulation before.

### 6.3 The fix

Replace `DT_REG_ADDR` with the peripheral base address directly:

```c
/*
 * RV_TIMER peripheral base address.
 * DT_REG_ADDR(DT_NODELABEL(mtimer)) returns 0x40100110 (the mtime register
 * address used by the riscv,machine-timer driver), not the peripheral base
 * 0x40100000. Using the DT macro causes CTRL (+0x004) and INTR_ENABLE (+0x100)
 * to be written to 0x40100114 and 0x40100210, causing a store access fault.
 * Source: TOP_EARLGREY_RV_TIMER_BASE_ADDR in top_earlgrey.h.
 */
#define RV_TIMER_BASE 0x40100000u
```

---

## Part 7 — Bug 3: pwrmgr CDC Sync Infinite Loop

### 7.1 Root cause

The original `soc_early_init_hook` contained:
```c
sys_write32(2u, PWRMGR_BASE + PWRMGR_RESET_EN_REG_OFFSET);
sys_write32(1u, PWRMGR_BASE + PWRMGR_CFG_CDC_SYNC_REG_OFFSET);
while (sys_read32(PWRMGR_BASE + PWRMGR_CFG_CDC_SYNC_REG_OFFSET)) {
}
```

The intent: enable watchdog reset, write CDC_SYNC to commit the change, then poll until the bit clears (indicating the change propagated across the clock domain crossing).

In the OpenTitan Verilator simulation, the pwrmgr CDC sync bit never clears automatically. The `while` loop spins forever. On real silicon this works correctly, but the simulation model does not implement the CDC synchronization behavior that would clear the bit.

This bug masked Bug 2: even if Bug 2 were fixed first, the CDC sync poll would have hung before reaching the timer init code.

### 7.2 The fix

Remove the pwrmgr block from `soc_early_init_hook`. The watchdog is not required for simulation and there is no timeout protection against the infinite poll.

Final `soc_early_init_hook`:
```c
void soc_early_init_hook(void)
{
    /* Enable the rv_timer hart and timer interrupt. */
    sys_write32(1u, RV_TIMER_BASE + RV_TIMER_CTRL_REG_OFFSET);
    sys_write32(1u, RV_TIMER_BASE + RV_TIMER_INTR_ENABLE_REG_OFFSET);
}
```

---

## Part 8 — Running the Simulation (Success)

After all three fixes, rebuild Zephyr and rerun:

```bash
# Rebuild
cd /home/omen/zephyrproject2/zephyr
west build -b opentitan_earlgrey samples/hello_world -d build_ot_hello

# Run
cd /home/omen/opentitan
$SIM --meminit=rom0,$ROM --meminit=otp,$OTP --meminit=flash0,$ELF

# In another terminal
tail -f uart0.log
```

Expected output:
```
I00001 test_rom.c:190] kChipInfo: scm_revision=54697461
I00002 test_rom.c:267] Test ROM complete, jumping to flash (addr: 20000400)!
*** Booting Zephyr OS build v4.3.0-7409-ga15d30472ffe ***
Hello World! opentitan_earlgrey/opentitan
```

**Boot sequence explained:**
1. Verilator sim loads ROM, OTP, and flash images into their respective memory regions
2. Ibex resets and begins executing from the ROM at `0x8000`
3. test_rom validates the Zephyr manifest header in flash
4. test_rom jumps to `0x20000400` (Zephyr entry point in flash)
5. Zephyr `_start` executes, calls `soc_early_init_hook` (timer init)
6. `PRE_KERNEL_1` init runs — `opentitan_pinmux_init` configures UART0 pins
7. UART driver initializes and enables the hardware
8. Zephyr kernel starts, `main()` runs, prints Hello World

---

## Part 9 — Swapping Zephyr Images

The RTL sim binary is fully cached after `bazel build //hw:verilator`. To run a different Zephyr image, just change `--meminit=flash0`:

```bash
$SIM --meminit=rom0,$ROM --meminit=otp,$OTP \
     --meminit=flash0,/path/to/different/zephyr.elf
```

No RTL rebuild needed. The ROM and OTP images also stay the same.

---

## Part 10 — Upstream PR

The three fixes were committed to a branch targeting `zephyrproject-rtos/zephyr`:

**Commit 1**: `boards: lowrisc: opentitan_earlgrey: add pinmux board init`
- Adds `opentitan_earlgrey.c` and `CMakeLists.txt`
- Routes UART0 TX → IOC4, UART0 RX ← IOC3 via pinmux registers

**Commit 2**: `soc: lowrisc: opentitan: fix RV_TIMER_BASE address`
- Replaces `DT_REG_ADDR(DT_NODELABEL(mtimer))` with `0x40100000u`
- Removes pwrmgr CDC sync infinite loop
- References the original broken commit `8dc3f856229`

Both commits carry:
```
Signed-off-by: Deyaa Al-Khatib <deyaanaser88@gmail.com>
```

Verified by booting `samples/hello_world` on the OpenTitan Earl Grey Verilator
simulation and observing `Hello World! opentitan_earlgrey/opentitan` on UART0.

---

## Quick Reference

### Full run script
```bash
#!/bin/bash
set -e
export PATH=/tools/verilator/4.210/bin:$PATH

OT=/home/omen/opentitan
ZEPHYR_ELF=${1:-/home/omen/zephyrproject2/zephyr/build_ot_hello/zephyr/zephyr.elf}

SIM=$OT/bazel-bin/hw/build.verilator_real/lowrisc_dv_top_earlgrey_chip_verilator_sim_0.1/sim-verilator/Vchip_sim_tb
ROM=$OT/bazel-bin/sw/device/lib/testing/test_rom/test_rom_sim_verilator.39.scr.vmem
OTP=$OT/bazel-bin/hw/top_earlgrey/data/otp/img_rma.24.vmem

$SIM --meminit=rom0,$ROM --meminit=otp,$OTP --meminit=flash0,$ZEPHYR_ELF &
SIM_PID=$!

sleep 2
echo "=== UART OUTPUT ==="
cat $OT/uart0.log

wait $SIM_PID
```

### Debugging a crash
```bash
# 1. Find where execution is stuck
tail -20 /home/omen/opentitan/trace_core_00000000.log

# 2. Find what function that address belongs to
riscv32-unknown-elf-objdump -d zephyr.elf | grep -A3 "<address>"

# 3. Find when the crash first occurred
grep -n "<address>" trace_core_00000000.log | head -1

# 4. Read mcause at the exception entry point
grep -n "mcause" trace_core_00000000.log | head -5
# mcause=7 → store/AMO access fault
# mcause=5 → load access fault
# mcause=2 → illegal instruction
# mcause=11 → environment call (ecall)
```
