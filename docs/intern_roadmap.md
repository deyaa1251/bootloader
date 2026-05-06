# Intern Roadmap — OpenTitan SoC Platform

## Overview

This roadmap covers 13 tasks spread across three tracks:

- **Karam SoC** (`/home/omen/firmware`) — a custom RISC-V SoC built on OpenTitan IP, with its own Verilator simulation, bare-metal software stack, and Zephyr RTOS port
- **OpenTitan Earl Grey** (`/home/omen/opentitan`) — the full upstream OpenTitan chip, simulated cycle-accurately in Verilator via Bazel, running Zephyr RTOS
- **Linux Kernel** (QEMU RISC-V virt) — Linux kernel module development on a RISC-V virtual machine, bridging the gap between bare-metal/RTOS driver models and the full Linux driver stack

Both embedded environments share the same Ibex RV32IMC core, TL-UL bus fabric, and OpenTitan peripheral IP. Skills learned on one transfer directly to the other. The Linux track uses QEMU's 64-bit RISC-V virt machine (which has an MMU and can run Linux) — Ibex itself cannot run Linux as it has no MMU.

**The learning progression is intentional:**
```
Bare-metal  →  registers directly, no abstraction
Zephyr      →  RTOS driver model (device tree, driver API, interrupts)
Linux       →  kernel driver model (platform bus, file_operations, IRQ, userspace)
```
Same peripheral concepts, three different abstraction layers. By the end interns understand why each layer exists and what it costs.

Tasks are ordered from foundational to advanced. Each task builds on the previous one.

---

## Environment Setup (Before Starting Any Task)

### Karam SoC Sim
```bash
cd /home/omen/firmware
# Build simulation
cd build && ninja
# Run a bare-metal ELF
./marno_soc_main_0/sim-verilator/Vtop_verilator -E <elf> -c 5000000
```

### OpenTitan Earl Grey Sim
```bash
cd /home/omen/opentitan
export PATH=/tools/verilator/4.210/bin:$PATH

SIM=./bazel-bin/hw/build.verilator_real/lowrisc_dv_top_earlgrey_chip_verilator_sim_0.1/sim-verilator/Vchip_sim_tb
ROM=bazel-bin/sw/device/lib/testing/test_rom/test_rom_sim_verilator.39.scr.vmem
OTP=bazel-bin/hw/top_earlgrey/data/otp/img_rma.24.vmem

$SIM --meminit=rom0,$ROM --meminit=otp,$OTP --meminit=flash0,<your_elf>
```

### Zephyr Build
```bash
cd /home/omen/zephyrproject2/zephyr
west build -b opentitan_earlgrey <sample_path> -d <build_dir>
```

---

## Task 1 — GPIO Blink on OpenTitan Sim

**Track:** OpenTitan Earl Grey Sim
**Difficulty:** Beginner
**Estimated Time:** 3–5 days

### Description
Write a bare-metal C program that toggles the OpenTitan GPIO pins in a repeating pattern. The OpenTitan Verilator simulation exposes GPIO as named Linux pipes — `gpio0-read` and `gpio0-write` — so the output can be read directly from the host terminal without any physical hardware. This task is the "hello world" of hardware peripherals.

### Objectives
- Understand how memory-mapped I/O works at the register level
- Learn how to navigate OpenTitan register documentation (hjson files and generated headers)
- Understand the difference between a peripheral's base address, register offset, and bit field
- Learn how the Verilator sim exposes DPI peripherals as host interfaces

### Technical Background
The OpenTitan GPIO peripheral is at base address `0x40040000`. It has 32 bidirectional pins. Key registers:
- `DIRECT_OUT` (offset `0x10`) — write a bitmask to drive output pins
- `DIRECT_OE` (offset `0x14`) — write a bitmask to enable output mode per pin
- `DATA_IN` (offset `0x00`) — read current pin values

The sim exposes GPIO via two FIFO pipes created at startup:
```
gpio0-read   — stream of pin states ('0', '1', or 'X')
gpio0-write  — write commands like 'h09' (high pin 9) or 'l31' (low pin 31)
```

### Deliverables
1. A C source file `sw/gpio_blink.c` that toggles pins 0–7 in a walking pattern with a delay loop between each step
2. A build entry in `sw/CMakeLists.txt` or a standalone Makefile
3. A screenshot or terminal recording showing `cat gpio0-read` outputting the expected toggling pattern
4. A one-page written explanation of how they found the register addresses (which file, which field)

---

## Task 2 — UART Echo Server on OpenTitan Sim

**Track:** OpenTitan Earl Grey Sim
**Difficulty:** Beginner–Intermediate
**Estimated Time:** 4–6 days

### Description
Write a bare-metal program that waits for a byte on UART RX, then sends it back on UART TX. The OpenTitan sim creates a PTY device (e.g. `/dev/pts/4`) for UART0 that can be connected to with `screen`. This creates a fully interactive terminal session with the simulated chip — type a character, see it echoed back.

### Objectives
- Understand UART framing and baud rate configuration at the register level
- Learn polling-based I/O vs interrupt-driven I/O
- Understand how the OpenTitan UART's TX/RX FIFOs work
- Practice reading the UART status register to know when data is ready

### Technical Background
OpenTitan UART0 is at `0x40000000`. Key registers:
- `CTRL` (offset `0x10`) — enable TX/RX, set baud rate divisor
- `STATUS` (offset `0x14`) — bits for TXFULL, RXEMPTY, TXIDLE
- `RDATA` (offset `0x1C`) — read one byte from RX FIFO
- `WDATA` (offset `0x18`) — write one byte to TX FIFO

The baud rate formula: `NCO = (baud_rate * 2^20) / clk_freq`. At 125MHz clock and 115200 baud this gives a specific NCO value to program into CTRL.

The pinmux must be configured before UART works — UART0 TX is on MIO pad IOC4, RX is on IOC3. The board init file in the Zephyr port shows the exact register writes needed.

### Deliverables
1. A bare-metal C program `sw/uart_echo.c` implementing the echo server
2. Documented baud rate calculation showing how they derived the NCO value
3. Terminal recording showing interactive echo session via `screen /dev/pts/X`
4. Extension (stretch): modify to echo back the received byte + 1 (so 'A' comes back as 'B')

---

## Task 3 — GDB Debugging on OpenTitan Sim via JTAG

**Track:** OpenTitan Earl Grey Sim
**Difficulty:** Intermediate
**Estimated Time:** 3–4 days

### Description
The OpenTitan Verilator sim exposes a virtual JTAG port on localhost. Using OpenOCD and GDB, connect to the running simulation, set breakpoints, inspect registers, and step through execution. This is the same debug flow used on real silicon — the sim is cycle-accurate so the debug experience is identical to a physical chip.

### Objectives
- Understand the JTAG debug transport and how it connects to the RISC-V debug module (rv_dm)
- Learn OpenOCD configuration and the `remote_bitbang` interface
- Practice basic GDB commands: breakpoints, stepping, register inspection, memory reads
- Understand the relationship between the ELF file, DWARF debug info, and source-level debugging

### Technical Background
The sim prints a JTAG port number at startup:
```
JTAG: Virtual JTAG interface dmi0 is listening on port 44853.
```

OpenOCD config to connect:
```
interface remote_bitbang
remote_bitbang_host localhost
remote_bitbang_port 44853
```

Then connect GDB:
```bash
riscv32-unknown-elf-gdb path/to/zephyr.elf
(gdb) target extended-remote localhost:3333
(gdb) monitor reset halt
(gdb) break main
(gdb) continue
```

### Deliverables
1. A working OpenOCD config file `debug/opentitan_sim.cfg`
2. A GDB session log showing: connection, halt, breakpoint at `main`, register dump at halt, memory read of the stack pointer region
3. A written explanation of what `mepc`, `mstatus`, and `mcause` contain at the point where they set a breakpoint
4. Extension (stretch): catch a `k_sys_fatal_error` in a deliberately broken Zephyr image and identify the crash cause from the GDB session alone

---

## Task 4 — Add UART1 to the Karam SoC

**Track:** Karam SoC RTL
**Difficulty:** Intermediate
**Estimated Time:** 1–2 weeks

### Description
The karam SoC currently has one UART instance. Add a second UART (UART1) to `rtl/soc_mod.sv`, connect it to the TL-UL crossbar, assign it a new base address, and wire its interrupt outputs to the PLIC. Write a bare-metal test that sends data on UART0 and receives it on UART1 by connecting their TX/RX pins in loopback. This task touches RTL, bus fabric configuration, and software — the full stack.

### Objectives
- Understand how to vendor and instantiate a new IP block in a TL-UL-based SoC
- Learn how the TL-UL crossbar address decode works
- Understand interrupt routing through the PLIC
- Practice writing a bare-metal multi-peripheral test

### Technical Background
The karam SoC uses the OpenTitan `uart` IP from `vendor/lowrisc_ip/ip/uart/`. Adding UART1 requires:
1. Instantiating a second `uart` module in `soc_mod.sv` with a new base address (e.g. `0x80010000`)
2. Adding a new device port to the TL-UL crossbar (`xbar_main.sv` or the hjson)
3. Connecting UART1 interrupt outputs to the PLIC `intr_src_i` vector (sources 10–18 following the existing UART0 pattern)
4. Connecting `uartdpi` in `dv/top_verilator.sv` to UART1's TX/RX pins as a second PTY

### Deliverables
1. RTL changes: `rtl/soc_mod.sv` with UART1 instantiated and connected
2. Updated crossbar: new device port for UART1 at `0x80010000`
3. Updated PLIC wiring: UART1 interrupt sources connected
4. Updated testbench: second `uartdpi` instance in `dv/top_verilator.sv`
5. Bare-metal test `sw/uart_loopback.c`: sends 256 bytes on UART0, receives them on UART1, verifies checksum
6. Simulation run showing the test passing with `PASS` printed to console

---

## Task 5 — Bare-Metal HMAC-SHA256 Test on OpenTitan Sim

**Track:** OpenTitan Earl Grey Sim
**Difficulty:** Intermediate
**Estimated Time:** 1 week

### Description
Use the OpenTitan HMAC hardware block to compute SHA-256 of a known input string, then compare the hardware output against a known-good software reference value. This is the first crypto task and directly feeds into the wristband authentication project. HMAC in SHA-256 mode computes the standard SHA-256 hash when the key is all zeros or when used without the HMAC wrapper.

### Objectives
- Understand how a hardware hash accelerator works at the register level
- Learn the OpenTitan HMAC IP's message FIFO, command register, and digest output registers
- Understand the concept of hardware-software co-verification — comparing HW output to a known reference
- Practice reading OpenTitan hjson register definitions to drive a peripheral you've never used

### Technical Background
OpenTitan HMAC is at `0x41110000`. The flow is:
1. Write `CFG` register: set `sha_en=1`, `hmac_en=0` for pure SHA-256
2. Write `CMD` register: `hash_start=1`
3. Write message bytes to `MSG_FIFO` (offset `0x800`) in 32-bit words
4. Write `CMD`: `hash_process=1`
5. Poll `INTR_STATE` until `hmac_done=1`
6. Read 8x 32-bit words from `DIGEST_0` through `DIGEST_7`

Known test vector: SHA-256("abc") = `ba7816bf 8f01cfea 414140de 5dae2ec7 3b338c2b 4db684c1 14863da6 40644600`

### Deliverables
1. Bare-metal C program `sw/hmac_test.c` that computes SHA-256("abc") using the hardware
2. Comparison against the known vector — print `PASS` or `FAIL` with the actual digest
3. Written explanation of the FIFO padding rules (SHA-256 requires specific message padding)
4. Extension (stretch): run HMAC-SHA256 with a 32-byte key on a known HMAC test vector from RFC 4231

---

## Task 6 — Bare-Metal AES Encrypt/Decrypt on OpenTitan Sim

**Track:** OpenTitan Earl Grey Sim
**Difficulty:** Intermediate–Advanced
**Estimated Time:** 1–2 weeks

### Description
Use the OpenTitan AES hardware block to encrypt a 16-byte plaintext block with AES-128 in ECB mode, then decrypt the ciphertext and verify the roundtrip matches the original plaintext. OpenTitan's AES IP implements AES-128/192/256 with multiple modes (ECB, CBC, CTR, GCM). This task proves the crypto hardware is functional and gives hands-on experience with a hardware AES accelerator — one of the most common security primitives in embedded systems.

### Objectives
- Understand AES block cipher fundamentals (key, plaintext, ciphertext, modes)
- Learn how a hardware AES accelerator differs from a software implementation
- Practice writing key material and plaintext into hardware registers
- Understand how to poll for completion and read back results from hardware

### Technical Background
OpenTitan AES is at `0x41100000`. The flow for ECB encryption:
1. Write `CTRL_SHADOWED`: set `OPERATION=0` (encrypt), `MODE=ECB`, `KEY_LEN=128`
2. Write key shares to `KEY_SHARE0_0` through `KEY_SHARE0_3` (and zeros to SHARE1 for unmasked)
3. Write plaintext to `DATA_IN_0` through `DATA_IN_3`
4. Poll `STATUS` until `OUTPUT_VALID=1`
5. Read ciphertext from `DATA_OUT_0` through `DATA_OUT_3`

Known test vector (NIST FIPS-197 Appendix B):
- Key: `2b7e151628aed2a6abf7158809cf4f3c`
- Plaintext: `3243f6a8885a308d313198a2e0370734`
- Ciphertext: `3925841d02dc09fbdc118597196a0b32`

### Deliverables
1. Bare-metal C program `sw/aes_test.c` that encrypts then decrypts a known block
2. Verification against the NIST test vector — print `PASS` or `FAIL`
3. Written explanation of why AES uses "shadowed" registers (hint: fault injection protection)
4. Extension (stretch): implement AES-CBC with a 128-byte message using the hardware

---

## Task 7 — Zephyr GPIO Driver for OpenTitan

**Track:** Zephyr / OpenTitan Earl Grey Sim
**Difficulty:** Intermediate–Advanced
**Estimated Time:** 2 weeks

### Description
Write a Zephyr RTOS GPIO driver for the OpenTitan GPIO peripheral. Currently no GPIO driver exists for OpenTitan in Zephyr mainline — this is a real upstream contribution opportunity. The driver should follow the Zephyr `gpio` driver API and be tested on the OpenTitan Verilator sim using the `gpio0-read` and `gpio0-write` pipes. The deliverable is a PR-ready implementation targeting the Zephyr upstream repository.

### Objectives
- Understand the Zephyr driver model: device tree bindings, driver API, `DEVICE_DT_INST_DEFINE`
- Learn how Zephyr abstracts hardware through the `gpio_driver_api` struct
- Practice writing DTS bindings (`.yaml` file) for a new compatible string
- Understand interrupt-driven GPIO (pin change interrupts via PLIC)

### Technical Background
The driver lives at `drivers/gpio/gpio_opentitan.c`. It must implement:
- `gpio_opentitan_port_get_raw` — read `DATA_IN` register
- `gpio_opentitan_port_set_masked_raw` — write `DIRECT_OUT`
- `gpio_opentitan_port_toggle_bits` — read-modify-write `DIRECT_OUT`
- `gpio_opentitan_pin_configure` — set `DIRECT_OE` for output enable
- `gpio_opentitan_pin_interrupt_configure` — enable GPIO interrupts via `INTR_ENABLE`

The DTS node already exists in `opentitan_earlgrey.dtsi`:
```
gpio0: gpio@40040000 {
    compatible = "lowrisc,opentitan-gpio";
    reg = <0x40040000 0x1000>;
    interrupts = <23 1>;
};
```

Study `drivers/gpio/gpio_esp32.c` or `gpio_nrfx.c` as reference implementations.

### Deliverables
1. `drivers/gpio/gpio_opentitan.c` — full driver implementation
2. `dts/bindings/gpio/lowrisc,opentitan-gpio.yaml` — DTS binding file
3. `drivers/gpio/CMakeLists.txt` and `Kconfig` entries
4. A Zephyr test application that sets pins as output, writes a pattern, reads it back via loopback
5. Simulation run showing the test passing on the OpenTitan Verilator sim
6. PR description written in Zephyr contribution format (what, why, how tested)

---

## Task 8 — Submit the Three Zephyr Bug Fixes Upstream

**Track:** Zephyr upstream contribution
**Difficulty:** Beginner (technically) / Intermediate (process)
**Estimated Time:** 3–5 days

### Description
During simulation bringup, three bugs were found in Zephyr's OpenTitan support that prevent the board from booting at all. These bugs have existed since the board was added in January 2023 and have never been fixed. Package these fixes into a proper upstream Zephyr pull request following the project's contribution guidelines. This task is less about writing code and more about learning the open source contribution process — writing a good commit message, responding to review feedback, and getting code merged into a major open source project.

### The Three Bugs

**Bug 1: Wrong rv_timer base address**
`soc/lowrisc/opentitan/soc.c` uses `DT_REG_ADDR(DT_NODELABEL(mtimer))` which resolves to `0x40100110` (the `mtime` register address) instead of `0x40100000` (the peripheral base). This causes a store access fault during `soc_early_init_hook` before any UART output appears.

Fix: `#define RV_TIMER_BASE 0x40100000u`

**Bug 2: pwrmgr CDC sync infinite loop**
`soc_early_init_hook` polls `CFG_CDC_SYNC` until it reads zero, but in Verilator simulation this register never clears, causing the board to hang silently before reaching `main`.

Fix: Remove the pwrmgr watchdog enable and CDC sync poll block entirely.

**Bug 3: Missing pinmux board init**
The `opentitan_earlgrey` board has no `board.c` file. Without one, the pinmux is never configured, meaning UART TX/RX are not routed to any MIO pad and no UART output is ever produced.

Fix: Add `boards/lowrisc/opentitan_earlgrey/opentitan_earlgrey.c` with `SYS_INIT` pinmux configuration.

### Objectives
- Learn the git workflow for open source contributions: fork, branch, commit, push, PR
- Write a proper commit message following Zephyr's conventions
- Understand how to write a PR description that explains what, why, and how tested
- Practice responding to code review comments

### Deliverables
1. A fork of `zephyrproject-rtos/zephyr` with the three fixes on a feature branch
2. A single PR combining all three fixes with a clear description
3. CI passing on the PR (Zephyr runs automated checks)
4. Written summary of the review feedback received and how it was addressed

---

## Task 9 — CSRNG Entropy Test on OpenTitan Sim

**Track:** OpenTitan Earl Grey Sim
**Difficulty:** Advanced
**Estimated Time:** 2 weeks

### Description
Read random bytes from the OpenTitan CSRNG (Cryptographically Secure Random Number Generator) hardware and verify the output passes basic statistical entropy checks. CSRNG is a critical component of the wristband authentication project — it generates the nonces and keys used in FIDO2 credential creation. This task requires understanding a complex multi-IP dependency chain: CSRNG depends on EDN (Entropy Distribution Network) which depends on EntropySrc.

### Objectives
- Understand the OpenTitan entropy hierarchy: EntropySrc → CSRNG → EDN → consumers
- Learn how to initialize a multi-IP dependency chain at the register level
- Understand what "cryptographic randomness" means and how to verify it statistically
- Practice reading complex hjson register definitions for a sophisticated hardware block

### Technical Background
The entropy chain:
1. **EntropySrc** (`0x41160000`) — collects physical randomness from LFSR or hardware entropy source. In simulation use the software override mode (inject known seed via `SW_REGUPD` register)
2. **CSRNG** (`0x41150000`) — AES-CTR-DRBG implementation. Initialize with `INSTANTIATE` command, then issue `GENERATE` commands to produce random bits
3. **EDN0** (`0x41170000`) — distributes entropy to hardware consumers. Must be initialized before CSRNG output is usable

Basic entropy verification: collect 1024 bytes, verify:
- No run of more than 8 identical bytes
- Byte frequency distribution is roughly uniform (no byte appears more than 2x the expected rate)
- XOR of all bytes is non-zero

### Deliverables
1. Bare-metal C program `sw/csrng_test.c` that initializes the entropy chain and generates 1024 random bytes
2. Statistical check implementation — print `PASS` or `FAIL` with frequency distribution summary
3. Written explanation of AES-CTR-DRBG: what it is, why it's used, what "backtracking resistance" means
4. Extension (stretch): implement the CSRNG health tests described in NIST SP 800-90B

---

## Task 10 — SPI Flash Bootloader on OpenTitan Sim

**Track:** OpenTitan Earl Grey Sim + Bare-metal
**Difficulty:** Advanced
**Estimated Time:** 2–3 weeks

### Description
Write a bare-metal first-stage bootloader that runs from the OpenTitan flash region, reads a second-stage firmware image from an external SPI flash chip over the SPI Host peripheral, copies it into SRAM, and jumps to it. This is an end-to-end system task that touches every layer: SPI protocol, flash memory layout, memory copying, and bare-metal execution hand-off. A similar bootloader (`simulate_flash.c`) exists for the karam SoC — this task ports and extends that concept to the full OpenTitan platform.

### Objectives
- Understand the OpenTitan boot flow: ROM → flash → SRAM
- Learn SPI NOR flash protocol at the command level (READ, FAST_READ, JEDEC ID)
- Understand the OpenTitan SPI Host IP and its command/data FIFO model
- Practice bare-metal memory layout: linker scripts, section placement, execution handoff

### Technical Background
The OpenTitan SPI Host is at `0x40300000`. The SPI flash communication flow:
1. Initialize SPI Host: configure `CONFIGOPTS` (clock divider, CPOL, CPHA), enable with `CONTROL`
2. Assert CS, send `JEDEC_ID` command (0x9F), read 3 bytes to verify flash is responding
3. Send `FAST_READ` command (0x0B) with 24-bit address and 1 dummy byte, read N bytes of firmware
4. Copy read bytes to SRAM at `0x10000000`
5. Jump to `0x10000000` using a function pointer

The Verilator sim includes `dv/spiflash.v` — a behavioral PicoRV32-derived SPI NOR flash model. Pre-load it with a firmware binary using the `+firmware=` plusarg.

The second-stage firmware can be as simple as a bare-metal program that prints "Stage 2 loaded!" over UART.

### Deliverables
1. Bootloader source `sw/ot_bootloader.c` — first stage, runs from flash
2. Second stage `sw/ot_stage2.c` — loaded by bootloader into SRAM, prints confirmation
3. Linker script `sw/ot_bootloader.ld` placing bootloader at `0x20000400` (OpenTitan flash entry point)
4. Build script that: compiles both stages, converts stage2 to a hex file, pre-loads it into the sim flash model
5. Simulation run showing the full sequence: ROM boots → bootloader runs → SPI read → stage2 prints
6. Written explanation of the memory map used and why the bootloader cannot stay in SRAM

---

## Task 11 — Linux Hello World Kernel Module on RISC-V

**Track:** Linux Kernel / QEMU RISC-V
**Difficulty:** Beginner–Intermediate
**Estimated Time:** 3–5 days

### Description
Set up a RISC-V Linux environment using Buildroot and QEMU, then write and load a basic "Hello World" kernel module. This is the entry point to Linux kernel development — no hardware, no complex driver model, just understanding how kernel modules work, how they are loaded and unloaded, and how they communicate with the kernel. Every Linux driver starts here.

### Objectives
- Build a minimal RISC-V Linux image using Buildroot
- Understand the difference between kernel space and user space
- Learn the Linux kernel module lifecycle: `module_init`, `module_exit`, `insmod`, `rmmod`, `lsmod`
- Understand `printk` and how to read kernel logs via `dmesg`
- Learn how to cross-compile a kernel module for a target architecture

### Environment Setup
```bash
# Build RISC-V Linux image with Buildroot
git clone https://github.com/buildroot/buildroot
cd buildroot
make qemu_riscv64_virt_defconfig
make -j$(nproc)

# Boot Linux on QEMU RISC-V
qemu-system-riscv64 \
  -M virt -m 512M -nographic \
  -kernel output/images/Image \
  -drive file=output/images/rootfs.ext2,format=raw,id=hd0 \
  -device virtio-blk-device,drive=hd0 \
  -append "root=/dev/vda rw console=ttyS0"
```

Cross-compile a module:
```bash
make -C <buildroot>/output/build/linux-<version> \
  M=$(pwd) \
  ARCH=riscv \
  CROSS_COMPILE=<buildroot>/output/host/bin/riscv64-buildroot-linux-gnu- \
  modules
```

### Technical Background
A kernel module is a `.ko` file loaded into the running kernel at runtime. The minimal structure:
```c
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>

static int __init hello_init(void) {
    printk(KERN_INFO "Hello from RISC-V kernel!\n");
    return 0;
}

static void __exit hello_exit(void) {
    printk(KERN_INFO "Goodbye.\n");
}

module_init(hello_init);
module_exit(hello_exit);
MODULE_LICENSE("GPL");
```

Key concepts: `__init` and `__exit` annotations tell the kernel these functions can be freed after use. `KERN_INFO` is a log level — others include `KERN_ERR`, `KERN_DEBUG`, `KERN_WARNING`.

### Deliverables
1. Buildroot configuration and build instructions documented in a README
2. Kernel module `hello/hello.c` with `Makefile` for cross-compilation
3. Terminal recording showing: boot into RISC-V Linux → `insmod hello.ko` → `dmesg` output → `rmmod hello` → `dmesg` output again
4. Written explanation of the difference between `printk` and `printf` and why they exist separately

---

## Task 12 — Linux Character Device Driver on RISC-V

**Track:** Linux Kernel / QEMU RISC-V
**Difficulty:** Intermediate
**Estimated Time:** 1–2 weeks

### Description
Write a Linux character device driver that creates a `/dev/opentitan_uart` device node in userspace. The driver implements `open`, `read`, `write`, and `close` file operations backed by a kernel ring buffer. A userspace program can `write` bytes to the device and `read` them back. This teaches the core Linux driver model — the same pattern used by every real UART, SPI, and I2C driver in the kernel — and directly mirrors the OpenTitan UART register model the interns already understand from bare-metal and Zephyr.

### Objectives
- Understand the Linux character device model: major/minor numbers, `cdev`, `file_operations`
- Learn safe data transfer between kernel and userspace: `copy_to_user`, `copy_from_user`
- Understand dynamic memory allocation in the kernel: `kmalloc`, `kfree`
- Learn how to create device nodes automatically using `class_create` and `device_create`
- Practice reading/writing to a kernel ring buffer as a FIFO

### Technical Background
The character device registration flow:
```c
// 1. Allocate a major number dynamically
alloc_chrdev_region(&dev_num, 0, 1, "opentitan_uart");

// 2. Initialize and add the cdev
cdev_init(&my_cdev, &fops);
cdev_add(&my_cdev, dev_num, 1);

// 3. Create device class and node (/dev/opentitan_uart appears automatically)
my_class = class_create("opentitan");
device_create(my_class, NULL, dev_num, NULL, "opentitan_uart");
```

The `file_operations` struct ties system calls to driver functions:
```c
static struct file_operations fops = {
    .owner   = THIS_MODULE,
    .open    = uart_open,
    .read    = uart_read,
    .write   = uart_write,
    .release = uart_release,
};
```

The ring buffer backing the device should hold 256 bytes — `write()` fills it, `read()` drains it. Use a `kfifo` (kernel built-in FIFO) for simplicity.

### Deliverables
1. Kernel module `char_driver/opentitan_uart.c` implementing the character device
2. Userspace test program `char_driver/test.c`: opens `/dev/opentitan_uart`, writes "Hello OpenTitan", reads it back, prints confirmation
3. `Makefile` for cross-compilation
4. Terminal recording: module load → `ls -la /dev/opentitan_uart` → run test program → module unload
5. Written explanation of why `copy_to_user`/`copy_from_user` are necessary instead of direct pointer access

---

## Task 13 — Linux Platform Driver with Interrupt Handling on RISC-V

**Track:** Linux Kernel / QEMU RISC-V
**Difficulty:** Advanced
**Estimated Time:** 2 weeks

### Description
Write a Linux platform driver that registers against a device tree node, maps a memory-mapped peripheral into kernel virtual address space using `ioremap`, and handles interrupts using `request_irq`. A userspace process can block on `read()` until an interrupt fires, at which point the driver wakes it up using a wait queue. This is the complete Linux driver model — exactly what a real OpenTitan UART or GPIO driver would look like if OpenTitan ran Linux. This task ties together everything from Tasks 11 and 12 and completes the three-layer picture: bare-metal → Zephyr → Linux.

### Objectives
- Understand the Linux platform bus and device tree integration
- Learn `ioremap`/`iounmap` for memory-mapped peripheral access in the kernel
- Understand Linux interrupt handling: `request_irq`, `free_irq`, top-half vs bottom-half
- Learn wait queues: blocking a userspace `read()` until hardware signals completion
- Understand the platform driver probe/remove lifecycle

### Technical Background

**Platform driver registration:**
```c
static const struct of_device_id opentitan_uart_ids[] = {
    { .compatible = "lowrisc,opentitan-uart" },
    {}
};

static struct platform_driver opentitan_uart_driver = {
    .probe  = opentitan_uart_probe,
    .remove = opentitan_uart_remove,
    .driver = {
        .name           = "opentitan-uart",
        .of_match_table = opentitan_uart_ids,
    },
};
module_platform_driver(opentitan_uart_driver);
```

**In `probe`:**
```c
static int opentitan_uart_probe(struct platform_device *pdev) {
    struct resource *res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
    void __iomem *base = devm_ioremap_resource(&pdev->dev, res);
    int irq = platform_get_irq(pdev, 0);
    request_irq(irq, opentitan_uart_isr, 0, "opentitan-uart", dev);
}
```

**Wait queue for blocking read:**
```c
DECLARE_WAIT_QUEUE_HEAD(rx_wait);

// In ISR — wake up any blocked readers
wake_up_interruptible(&rx_wait);

// In read() — block until data arrives
wait_event_interruptible(rx_wait, !kfifo_is_empty(&rx_fifo));
```

QEMU's virt machine supports custom platform devices via device tree overlays — add a fake UART peripheral at a known address to test against.

### Deliverables
1. Kernel module `platform_driver/opentitan_uart_platform.c` — full platform driver
2. Device tree overlay `opentitan_uart.dts` adding the peripheral to the QEMU virt machine
3. Userspace test program that opens the device, blocks on `read()`, and prints data when it arrives
4. `Makefile` for cross-compilation
5. Terminal recording showing: DT overlay applied → driver probes → userspace blocks → interrupt injected → userspace unblocks with data
6. Written comparison (one page) of the three driver models: bare-metal, Zephyr, and Linux — what each layer adds and what it costs in complexity and performance

---

## Summary Table

| # | Task | Track | Difficulty | Time |
|---|---|---|---|---|
| 1 | GPIO Blink | OpenTitan Sim | Beginner | 3–5 days |
| 2 | UART Echo Server | OpenTitan Sim | Beginner–Mid | 4–6 days |
| 3 | GDB via JTAG | OpenTitan Sim | Intermediate | 3–4 days |
| 4 | Add UART1 to Karam SoC | Karam RTL | Intermediate | 1–2 weeks |
| 5 | HMAC-SHA256 Test | OpenTitan Sim | Intermediate | 1 week |
| 6 | AES Encrypt/Decrypt | OpenTitan Sim | Mid–Advanced | 1–2 weeks |
| 7 | Zephyr GPIO Driver | Zephyr | Mid–Advanced | 2 weeks |
| 8 | Zephyr Bug Fix PR | Zephyr upstream | Beginner/Mid | 3–5 days |
| 9 | CSRNG Entropy Test | OpenTitan Sim | Advanced | 2 weeks |
| 10 | SPI Flash Bootloader | OpenTitan Sim | Advanced | 2–3 weeks |
| 11 | Linux Hello World Module | Linux / QEMU RISC-V | Beginner–Mid | 3–5 days |
| 12 | Linux Character Device Driver | Linux / QEMU RISC-V | Intermediate | 1–2 weeks |
| 13 | Linux Platform Driver + IRQ | Linux / QEMU RISC-V | Advanced | 2 weeks |
