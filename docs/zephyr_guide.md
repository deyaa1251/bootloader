# Zephyr RTOS on OpenTitan-based SoCs — Complete Guide

## Overview

This document covers everything done to bring Zephyr RTOS onto two platforms:

1. **Karam SoC** — a custom RISC-V SoC built from OpenTitan IP, with a fully custom Zephyr board port, interrupt-driven UART driver, PLIC, rv_timer, and interactive shell
2. **OpenTitan Earl Grey** — the full upstream OpenTitan chip running on Bazel/Verilator simulation, including three upstream bug fixes submitted as a PR

Both platforms share the same Ibex RV32IMC core, TL-UL bus fabric, and OpenTitan peripheral IP. Everything learned on one transfers directly to the other.

---

## Part 1 — Understanding the Zephyr Board/SoC File Structure

Before writing a single line of code, you must understand how Zephyr organizes its hardware support. There are three distinct layers, each owning different responsibilities.

### The Three Layers

```
Application layer   →  prj.conf, app CMakeLists.txt, main.c
Board layer         →  board.dts, board_defconfig, board.c, CMakeLists.txt, board.yml, Kconfig
SoC layer           →  soc.c, soc.yml, Kconfig.soc, Kconfig.defconfig, CMakeLists.txt
```

**The rule for deciding which layer owns something:**
- If it is specific to one physical board (pin assignments, onboard LEDs, specific connectors) → board layer
- If it applies to any board using this SoC family (clock init, interrupt controller config, core-level setup) → SoC layer
- If it is application behavior → application layer

### Board Layer Files and Their Jobs

| File | Job |
|---|---|
| `board.yml` | Declares the board to west: SoC family, vendor, supported qualifiers |
| `board.dts` | Device tree — describes all hardware: peripherals, base addresses, interrupts, clocks |
| `board_defconfig` | Default Kconfig selections for this board (what drivers to enable by default) |
| `CMakeLists.txt` | Adds `board.c` to the build |
| `board.c` | Early hardware init — pinmux, clock routing, anything that must run before drivers |
| `Kconfig` | Board-specific Kconfig options exposed to menuconfig |

### SoC Layer Files and Their Jobs

| File | Job |
|---|---|
| `soc.yml` | Declares the SoC to Zephyr: architecture, series, CPU |
| `soc.c` | SoC-level early init: timer enable, core-level hardware that all boards share |
| `Kconfig.soc` | Declares the SoC Kconfig symbol |
| `Kconfig.defconfig` | Default values for SoC-level Kconfig options (e.g. NUM_IRQS) |
| `CMakeLists.txt` | Adds soc.c and any SoC-level assembly to the build |

### The DTS → Driver Connection

This is the most important thing to understand. When you write:
```dts
uart0: serial@80000000 {
    compatible = "lowrisc,opentitan-uart";
    reg = <0x80000000 0x1000>;
    interrupts = <1 1>, <2 1>;
    status = "okay";
};
```

Zephyr does the following chain:
1. Sees `compatible = "lowrisc,opentitan-uart"`
2. Finds the binding file `dts/bindings/serial/lowrisc,opentitan-uart.yaml`
3. The driver `drivers/serial/uart_opentitan.c` declares `DT_DRV_COMPAT lowrisc_opentitan_uart`
4. `DEVICE_DT_INST_DEFINE` macro auto-generates the device struct from DTS properties
5. The driver's `config` struct gets `base`, `nco_reg`, and `irq_config_func` populated from DTS

You never manually pass a base address to a driver. The DTS is the single source of truth.

---

## Part 2 — The Karam SoC Board Port

### 2.1 Directory Structure Created

```
zephyrproject2/zephyr/
├── boards/TheFifth/karam/
│   ├── board.yml
│   ├── karam.dts
│   ├── karam_defconfig
│   ├── CMakeLists.txt
│   └── karam.c  (pinmux/early init — not needed for karam, UART is direct)
└── soc/TheFifth/karam/
    ├── soc.yml
    ├── soc.c
    ├── Kconfig.soc
    ├── Kconfig.defconfig
    └── CMakeLists.txt
```

### 2.2 The Device Tree (karam.dts)

The DTS describes the karam memory map:

```dts
/dts-v1/;

/ {
    #address-cells = <1>;
    #size-cells = <1>;

    chosen {
        zephyr,console = &uart0;
        zephyr,shell-uart = &uart0;
        zephyr,sram = &sram0;
    };

    sram0: memory@100000 {
        compatible = "mmio-sram";
        reg = <0x100000 0x20000>;   /* 128KB at 0x100000 */
    };

    soc {
        #address-cells = <1>;
        #size-cells = <1>;
        compatible = "simple-bus";
        ranges;

        /* PLIC — SiFive-compatible, 186 interrupt sources */
        plic: interrupt-controller@48000000 {
            compatible = "sifive,plic-1.0.0";
            reg = <0x48000000 0x4000000>;
            #interrupt-cells = <2>;
            interrupt-controller;
            riscv,max-priority = <7>;
            riscv,ndev = <186>;
        };

        /* rv_timer — standard RISC-V machine timer */
        mtimer: timer@40500000 {
            compatible = "riscv,machine-timer";
            reg = <0x40500110 0x8>, <0x40500118 0x8>;
            interrupts-extended = <&cpu0_intc 7>;
        };

        /* UART0 */
        uart0: serial@80000000 {
            compatible = "lowrisc,opentitan-uart";
            reg = <0x80000000 0x1000>;
            interrupts = <1 1>, <2 1>;
            interrupt-parent = <&plic>;
            clock-frequency = <50000000>;
            current-speed = <115200>;
            status = "okay";
        };
    };
};
```

**Key address map for karam:**
- SRAM: `0x100000` (128KB)
- UART0: `0x80000000`
- rv_timer mtime: `0x40500110`, mtimecmp: `0x40500118`
- rv_plic: `0x48000000`

### 2.3 The Defconfig (karam_defconfig)

```kconfig
CONFIG_RISCV=y
CONFIG_SOC_SERIES_KARAM=y
CONFIG_BOARD_KARAM=y

# Clock
CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC=50000000

# UART
CONFIG_SERIAL=y
CONFIG_UART_OPENTITAN=y

# PLIC
CONFIG_RISCV_HAS_PLIC=y

# Shell
CONFIG_SHELL=y
CONFIG_SHELL_BACKEND_SERIAL=y
CONFIG_SHELL_BACKEND_SERIAL_API_INTERRUPT_DRIVEN=y
```

### 2.4 Critical Kconfig: MAX_IRQ_PER_AGGREGATOR

This is the most important SoC-level Kconfig value. Without it, every IRQ calls `z_irq_spurious` and panics the kernel.

In `soc/TheFifth/karam/Kconfig.defconfig`:
```kconfig
config MAX_IRQ_PER_AGGREGATOR
    default 187
```

The value must be at least as large as the number of PLIC interrupt sources (186) plus one. Getting this wrong causes a kernel panic on the first interrupt with no useful error message.

### 2.5 PLIC Interrupt Map for Karam

The karam SoC wires PLIC sources as follows:

| PLIC Source | Signal |
|---|---|
| 0 | Tied to 0 (reserved) |
| 1 | `intr_uart_tx_watermark` |
| 2 | `intr_uart_rx_watermark` |
| 3 | `intr_uart_tx_done` |
| 4 | `intr_uart_rx_overflow` |
| 5 | `intr_uart_rx_frame_err` |
| 6 | `intr_uart_rx_break_err` |
| 7 | `intr_uart_rx_timeout` |
| 8 | `intr_uart_rx_parity_err` |
| 9 | `intr_uart_tx_empty` |

The DTS `interrupts` property for uart0 is `<1 1>, <2 1>` — source 1 (tx_watermark) and source 2 (rx_watermark), both at priority 1.

---

## Part 3 — The Interrupt-Driven UART Driver

### 3.1 Why Interrupt-Driven UART Matters

The upstream `uart_opentitan.c` was polling-only — it busywaited on the STATUS register. This blocks the CPU and makes the Zephyr shell unusable because the shell requires interrupt-driven TX/RX to work asynchronously.

### 3.2 What Was Added

The driver at `drivers/serial/uart_opentitan.c` was extended from ~120 lines to ~299 lines. The key additions:

**Data struct** (per-device runtime state):
```c
struct uart_opentitan_data {
    uart_irq_callback_user_data_t cb;
    void *cb_data;
};
```

**New API functions implemented:**
```c
uart_opentitan_fifo_fill()      — write bytes to TX FIFO
uart_opentitan_fifo_read()      — read bytes from RX FIFO
uart_opentitan_irq_tx_enable()  — enable TX watermark interrupt
uart_opentitan_irq_tx_disable() — disable TX watermark interrupt
uart_opentitan_irq_tx_ready()   — check if TX FIFO has space
uart_opentitan_irq_rx_enable()  — enable RX watermark interrupt
uart_opentitan_irq_rx_disable() — disable RX watermark interrupt
uart_opentitan_irq_rx_ready()   — check if RX FIFO has data
uart_opentitan_irq_is_pending() — check if any IRQ is pending
uart_opentitan_irq_update()     — clear handled interrupt state
uart_opentitan_irq_callback_set() — register user callback
uart_opentitan_isr()            — the actual ISR
```

**Critical detail about PLIC level-triggered interrupts:**

The OpenTitan UART tx_watermark interrupt is LEVEL-triggered, not edge-triggered. This means if you don't disable the interrupt before returning from the ISR, it fires again immediately in an infinite loop. The ISR must:

```c
static void uart_opentitan_isr(const struct device *dev)
{
    struct uart_opentitan_data *data = dev->data;

    /* Disable interrupt BEFORE calling callback to prevent re-entry */
    uart_opentitan_irq_tx_disable(dev);

    if (data->cb) {
        data->cb(dev, data->cb_data);
    }
}
```

**IRQ config macro** — registers the ISR for BOTH PLIC sources (tx_watermark at index 0, rx_watermark at index 1):
```c
#define UART_OPENTITAN_IRQ_CONFIG(n)                            \
    static void uart_opentitan_irq_config_##n(const struct device *dev) \
    {                                                           \
        IRQ_CONNECT(DT_INST_IRQ_BY_IDX(n, 0, irq),            \
                    DT_INST_IRQ_BY_IDX(n, 0, priority),        \
                    uart_opentitan_isr, DEVICE_DT_INST_GET(n), 0); \
        irq_enable(DT_INST_IRQ_BY_IDX(n, 0, irq));            \
        IRQ_CONNECT(DT_INST_IRQ_BY_IDX(n, 1, irq),            \
                    DT_INST_IRQ_BY_IDX(n, 1, priority),        \
                    uart_opentitan_isr, DEVICE_DT_INST_GET(n), 0); \
        irq_enable(DT_INST_IRQ_BY_IDX(n, 1, irq));            \
    }
```

### 3.3 The uartdpi PTY Fix

The Verilator testbench uses `uartdpi` to expose the UART as a PTY device. The original code had a bug where the slave file descriptor was not closed after calling `ttyname_r`, preventing `screen` from opening the PTY.

Fix in `vendor/lowrisc_ip/dv/dpi/uartdpi/uartdpi.c`:
```c
// After ttyname_r(), close the slave fd so screen can open it
close(ctx->device);
// Remove the duplicate close() call in uartdpi_close()
```

Without this fix, `screen /dev/pts/X` hangs with "Permission denied" or similar errors.

### 3.4 The SLPBK (Sys Loopback) Pitfall

Do NOT enable `SLPBK` (system loopback) in the UART CTRL register. When enabled, it forces the TX pin HIGH permanently, killing uartdpi reception. The uartdpi model sees a constant HIGH as an idle line and never detects start bits.

---

## Part 4 — Building and Running the Karam Shell

### 4.1 Build

```bash
cd /home/omen/zephyrproject2/zephyr

# Shell sample
west build -b karam samples/subsys/shell/shell_module \
  -d build_karam_shell \
  -- -DCONF_FILE="prj.conf boards/karam.conf"

# Or hello_world
west build -b karam samples/hello_world -d build_karam
```

### 4.2 Run on Karam Verilator Sim

```bash
cd /home/omen/firmware

./build/marno_soc_main_0/sim-verilator/Vtop_verilator \
  -E /home/omen/zephyrproject2/zephyr/build_karam_shell/zephyr/zephyr.elf \
  -c 50000000
```

The sim prints a PTY path at startup, e.g.:
```
UART: Created /dev/pts/3
```

Connect to it:
```bash
screen /dev/pts/3
```

You should see the Zephyr shell prompt:
```
uart:~$
```

### 4.3 Useful Shell Commands

```bash
# List all devices and their init status
uart:~$ device list

# Show all threads and stack usage
uart:~$ kernel threads

# Read a peripheral register directly (UART STATUS at 0x80000014)
uart:~$ devmem 0x80000014

# Write to a register
uart:~$ devmem 0x80000018 32 0x41

# Show command history
uart:~$ history

# Kernel uptime
uart:~$ kernel uptime

# Reboot
uart:~$ kernel reboot cold
```

---

## Part 5 — OpenTitan Earl Grey Upstream Fixes

### 5.1 Background

The `opentitan_earlgrey` board has been in Zephyr since January 2023 but was never successfully booted on the full OpenTitan Verilator simulation. Three bugs prevented it from working. All three were found during simulation bringup and fixed.

### 5.2 Bug 1 — Missing Pinmux Board Init

**Problem**: The board directory had no `CMakeLists.txt` and no `board.c`. Without a board init file, the OpenTitan pinmux is never configured. UART0 TX and RX are muxed signals — they default to unconnected. No UART output is ever produced regardless of what the driver does.

**Fix**: Create `boards/lowrisc/opentitan_earlgrey/CMakeLists.txt`:
```cmake
zephyr_sources(opentitan_earlgrey.c)
```

Create `boards/lowrisc/opentitan_earlgrey/opentitan_earlgrey.c`:
```c
#include <zephyr/init.h>
#include <zephyr/arch/cpu.h>

/*
 * Pinmux (PINMUX_AON) base: TOP_EARLGREY_PINMUX_AON_BASE_ADDR = 0x40460000
 * Offsets from pinmux.hjson:
 *   MIO_PERIPH_INSEL_0 = 0xe8
 *   MIO_OUTSEL_0       = 0x288
 * Pin assignments from top_earlgrey.h + pinmux.c (kInputUart0, kOutputUart0):
 *   UART0 RX: periph_in[42] = insel 27 (IOC3)
 *   UART0 TX: mio_out[26]   = outsel 45 (Uart0Tx)
 */
#define PINMUX_BASE           0x40460000u
#define PERIPH_INSEL_0_OFFSET 0x00e8u
#define MIO_OUTSEL_0_OFFSET   0x0288u
#define UART0_RX_PERIPH_IDX   42u
#define UART0_RX_INSEL        27u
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

**Why PRE_KERNEL_1?** The UART driver initializes during POST_KERNEL. Pinmux must be configured before the driver starts. PRE_KERNEL_1 priority 0 is the earliest possible point in the Zephyr boot sequence after the core is running.

**How the pinmux values were found:**
- Base address: `hw/top_earlgrey/sw/autogen/top_earlgrey.h` → `TOP_EARLGREY_PINMUX_AON_BASE_ADDR`
- Register offsets: `bazel build //hw/top:pinmux_c_regs` → `bazel-bin/hw/top/pinmux_regs.h`
- Pin indices: `hw/top_earlgrey/sw/autogen/top_earlgrey.h` enums + `sw/device/silicon_creator/lib/drivers/pinmux.c`

### 5.3 Bug 2 — Wrong RV_TIMER_BASE Address

**Problem**: `soc/lowrisc/opentitan/soc.c` uses:
```c
#define RV_TIMER_BASE (DT_REG_ADDR(DT_NODELABEL(mtimer)))
```

The `riscv,machine-timer` DTS node is:
```dts
mtimer: timer@40100110 {
    compatible = "riscv,machine-timer";
    reg = <0x40100110 0x8>, <0x40100118 0x8>;
```

`DT_REG_ADDR` returns `0x40100110` — the `mtime` register address, as required by the standard timer driver. But `soc.c` is not the timer driver. It is initializing the rv_timer **peripheral** and needs the peripheral base `0x40100000`.

The result:
```
RV_TIMER_BASE + 0x004 = 0x40100114  (CTRL)    → write succeeds
RV_TIMER_BASE + 0x100 = 0x40100210  (INTR_EN) → store/AMO access fault (mcause=7)
```

The fault fires before any UART output appears, making the board look completely dead.

**Introduced by**: commit `8dc3f856229c` ("hwmv2: Introduce Hardware model version 2 and convert devices"), February 2024.

**How it was found**: Ibex instruction trace (`trace_core_00000000.log`) showed `mcause=7` at `mepc=0x200019c4`. Disassembly of that address pointed to `soc_early_init_hook`. The offending write was `sw a4, 0(a5)` where `a5 = 0x40100210`.

**Fix**:
```c
/*
 * RV_TIMER peripheral base address.
 * DT_REG_ADDR(DT_NODELABEL(mtimer)) returns 0x40100110 (the mtime register
 * address used by the riscv,machine-timer driver), not the peripheral base
 * 0x40100000. Using the DT macro causes a store access fault in
 * soc_early_init_hook. Source: TOP_EARLGREY_RV_TIMER_BASE_ADDR in
 * top_earlgrey.h.
 */
#define RV_TIMER_BASE 0x40100000u
```

### 5.4 Bug 3 — pwrmgr CDC Sync Infinite Loop

**Problem**: `soc_early_init_hook` polls a power manager register:
```c
sys_write32(1u, PWRMGR_BASE + PWRMGR_CFG_CDC_SYNC_REG_OFFSET);
while (sys_read32(PWRMGR_BASE + PWRMGR_CFG_CDC_SYNC_REG_OFFSET)) {
}
```

In the OpenTitan Verilator simulation, the pwrmgr CDC sync bit never clears. The loop spins forever, blocking execution before the timer init code is ever reached. On real silicon this works correctly.

**Fix**: Remove the pwrmgr block entirely from `soc_early_init_hook`.

### 5.5 Final soc.c After All Fixes

```c
/*
 * Copyright (c) 2023 Rivos Inc.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/arch/cpu.h>
#include <zephyr/devicetree.h>
#include <zephyr/init.h>

#define RV_TIMER_BASE                   0x40100000u
#define RV_TIMER_CTRL_REG_OFFSET        0x004
#define RV_TIMER_INTR_ENABLE_REG_OFFSET 0x100

void soc_early_init_hook(void)
{
    sys_write32(1u, RV_TIMER_BASE + RV_TIMER_CTRL_REG_OFFSET);
    sys_write32(1u, RV_TIMER_BASE + RV_TIMER_INTR_ENABLE_REG_OFFSET);
}
```

---

## Part 6 — The Zephyr Boot Sequence

Understanding this sequence is essential for debugging. When something fails silently, knowing where in the sequence to look saves hours.

```
1. Ibex reset vector → _start (assembly)
2. Stack pointer setup, BSS clear, data section copy
3. soc_early_init_hook()          ← soc.c, before any Zephyr init
4. PRE_KERNEL_1 SYS_INIT calls    ← board.c pinmux runs here
5. PRE_KERNEL_2 SYS_INIT calls    ← low-level drivers
6. Interrupt controller init (PLIC)
7. POST_KERNEL SYS_INIT calls     ← UART driver, timer driver init here
8. APPLICATION SYS_INIT calls
9. main() thread starts
10. Shell thread starts (if CONFIG_SHELL=y)
```

If you crash in step 3, no UART output ever appears — the driver hasn't started yet.
If you crash in step 4, same result — UART driver starts in step 7.
This is why the OpenTitan bugs were so hard to notice: the crash was in step 3 (soc.c) and step 4 (pinmux never ran), so the board looked completely dead with zero output.

---

## Part 7 — Enabling Shell Features

### 7.1 Kconfig Options for Common Shell Modules

Add these to `prj.conf` or `board_defconfig` to enable additional shell commands:

```kconfig
# Core shell (required)
CONFIG_SHELL=y
CONFIG_SHELL_BACKEND_SERIAL=y
CONFIG_SHELL_BACKEND_SERIAL_API_INTERRUPT_DRIVEN=y

# devmem — read/write arbitrary memory addresses
CONFIG_DEVMEM_SHELL=y

# Kernel commands (threads, stacks, reboot)
CONFIG_KERNEL_SHELL=y

# Device list
CONFIG_DEVICE_SHELL=y

# GPIO commands (requires GPIO driver)
CONFIG_GPIO_SHELL=y

# I2C scan and register access (requires I2C driver)
CONFIG_I2C_SHELL=y

# Flash read/write/erase (requires flash driver)
CONFIG_FLASH_SHELL=y

# Logging control
CONFIG_LOG=y
CONFIG_LOG_SHELL=y

# Runtime statistics
CONFIG_STATS=y
CONFIG_STATS_SHELL=y
```

### 7.2 Writing a Custom Shell Command

Register your own commands with `SHELL_CMD_REGISTER`. Useful for testing hardware drivers interactively:

```c
#include <zephyr/shell/shell.h>

static int cmd_hmac_hash(const struct shell *sh, size_t argc, char **argv)
{
    if (argc < 2) {
        shell_error(sh, "Usage: hmac hash <string>");
        return -EINVAL;
    }
    /* Call your HMAC driver here */
    shell_print(sh, "Hash: <result>");
    return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(hmac_cmds,
    SHELL_CMD(hash, NULL, "Compute HMAC-SHA256", cmd_hmac_hash),
    SHELL_SUBCMD_SET_END
);

SHELL_CMD_REGISTER(hmac, &hmac_cmds, "HMAC commands", NULL);
```

After adding this and rebuilding, `uart:~$ hmac hash hello` calls your function directly.

---

## Part 8 — Debugging Techniques

### 8.1 Using the Ibex Instruction Trace

The Verilator sim generates `trace_core_00000000.log` — a complete record of every instruction executed. Format:

```
<cycle>  <retired>  <pc>  <instruction_hex>  <disasm>  <register_effects>
```

**Find where a crash occurred:**
```bash
# Find first occurrence of the halt address
grep -n "2000231c" trace_core_00000000.log | head -1

# Read instructions just before the halt
LINE=<line_number>
sed -n "$((LINE-30)),${LINE}p" trace_core_00000000.log
```

**Find mcause at an exception:**
```bash
grep "mcause" trace_core_00000000.log | head -5
```

Common mcause values:
| Value | Meaning |
|---|---|
| 2 | Illegal instruction |
| 4 | Load address misaligned |
| 5 | Load access fault |
| 6 | Store/AMO address misaligned |
| 7 | Store/AMO access fault ← most common in OpenTitan |
| 11 | Environment call (ecall) |

**Decode a fault address:**
```bash
riscv32-unknown-elf-objdump -d zephyr.elf | grep -A5 "<address>"
```

### 8.2 Using devmem for Live Register Inspection

With the shell running on the karam SoC, inspect any register live:

```bash
# Read UART0 STATUS register
uart:~$ devmem 0x80000014

# Read PLIC pending register
uart:~$ devmem 0x48001000

# Read rv_timer mtime low word
uart:~$ devmem 0x40500110

# Write to UART WDATA (send byte 'A' = 0x41)
uart:~$ devmem 0x80000018 32 0x41
```

This replaces the entire compile-flash-debug cycle for register-level debugging.

### 8.3 Using kernel threads to Debug Hangs

If the system is running but something is stuck:

```bash
uart:~$ kernel threads
```

Output shows each thread: name, state (running/pending/suspended), stack usage. A thread stuck in `pending` on a semaphore or waiting for an IRQ that never fires is immediately visible.

---

## Part 9 — Upstream PR Submission

### 9.1 The Three Fixes as a PR

The OpenTitan Earl Grey fixes were committed and submitted to `zephyrproject-rtos/zephyr`:

- **Branch**: `fix/opentitan-earlgrey-boot`
- **Fork**: `https://github.com/deyaa1251/zephyr`
- **Commits**:
  1. `boards: lowrisc: opentitan_earlgrey: add pinmux board init`
  2. `soc: lowrisc: opentitan: fix RV_TIMER_BASE address`

### 9.2 Contribution Checklist

Before opening any Zephyr PR:

```bash
# 1. Run checkpatch on your commits
./scripts/checkpatch.pl --git HEAD~N..HEAD

# 2. Rebase to current upstream main
git fetch origin
git rebase origin/main

# 3. Verify build still passes
west build -b opentitan_earlgrey samples/hello_world -d build_test
rm -rf build_test

# 4. Push to your fork
git push myfork HEAD:your-branch-name

# 5. Open PR on GitHub:
#    base: zephyrproject-rtos/zephyr main
#    head: your-fork/your-branch
```

**Commit message format** (Zephyr requirement):
```
area: subsystem: short description under 72 chars

Detailed explanation of what was wrong, why it was wrong,
and how the fix addresses it. Reference any related commits
using format: commit <12+chars> ("title line").

Signed-off-by: Your Name <your@email.com>
```

**Git commit reference format** (enforced by checkpatch):
```
# Wrong:
commit 8dc3f856229 (hwmv2: Port ...)

# Correct:
commit 8dc3f856229c ("hwmv2: Introduce Hardware model version 2 and convert devices")
```

---

## Part 10 — Quick Reference

### Build Commands

```bash
# Karam hello_world
west build -b karam samples/hello_world -d build_karam

# Karam shell
west build -b karam samples/subsys/shell/shell_module -d build_karam_shell

# OpenTitan Earl Grey hello_world
west build -b opentitan_earlgrey samples/hello_world -d build_ot_hello
```

### Run Commands

```bash
# Karam sim
cd /home/omen/firmware
./build/marno_soc_main_0/sim-verilator/Vtop_verilator \
  -E <elf> -c 50000000

# OpenTitan sim
cd /home/omen/opentitan
export PATH=/tools/verilator/4.210/bin:$PATH
SIM=./bazel-bin/hw/build.verilator_real/lowrisc_dv_top_earlgrey_chip_verilator_sim_0.1/sim-verilator/Vchip_sim_tb
ROM=bazel-bin/sw/device/lib/testing/test_rom/test_rom_sim_verilator.39.scr.vmem
OTP=bazel-bin/hw/top_earlgrey/data/otp/img_rma.24.vmem
$SIM --meminit=rom0,$ROM --meminit=otp,$OTP --meminit=flash0,<elf>
```

### Zephyr SDK Version Requirements

| Zephyr Version | Required SDK |
|---|---|
| 4.3.x | 0.16.8 |
| 4.4.x+ | 1.0.1+ |

SDK download: https://github.com/zephyrproject-rtos/sdk-ng/releases

Install:
```bash
tar xf zephyr-sdk-1.0.1_linux-x86_64_gnu.tar.xz -C ~
~/zephyr-sdk-1.0.1/setup.sh
```

### ELF Locations

| Build | ELF Path |
|---|---|
| Karam hello_world | `build_karam/zephyr/zephyr.elf` |
| Karam shell | `build_karam_shell/zephyr/zephyr.elf` |
| OpenTitan hello_world | `build_ot_hello/zephyr/zephyr.elf` |
| OpenTitan shell | `build_ot_shell/zephyr/zephyr.elf` |
