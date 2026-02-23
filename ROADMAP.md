# Firmware Project Roadmap
# Ibex SoC — Bootloader → Bare-metal → Zephyr

---

## HOW TO READ THIS

Each step has:
- **Goal** — what you are building
- **Files** — what to create or modify
- **Validation** — how you know it works before moving on
- **Blocker** — what must be done before this step

Do not move to the next step until the current validation passes.

---

## CURRENT STATE

- [x] SPI Host driver (polling, QSPI)
- [x] UART TX driver (polling)
- [x] Flash power-up + QSPI read (0xEB)
- [x] 4-byte copy flash → SRAM
- [ ] Everything else below

---

## PHASE 1 — BOOTLOADER

Goal: Ibex boots, reads a full firmware binary from SPI flash, copies it to SRAM, jumps to it.

---

### Step 1.1 — Design the flash image layout

**Goal:** Define where in flash the application firmware lives and how the bootloader finds it.

Use a simple header at flash offset 0x000000:

```
Flash offset 0x000000:  [4 bytes] magic number    = 0xDEADC0DE
Flash offset 0x000004:  [4 bytes] image size       = N bytes
Flash offset 0x000008:  [4 bytes] entry point      = 0x00110000 (always for now)
Flash offset 0x00000C:  [N bytes] application binary
```

**Files:**
- Document this in a comment at the top of `sw/simulate_flash.c`
- Update `dv/spiflash.v` — place a test application binary starting at offset 0x00000C in flash memory

**Validation:**
- Read flash offset 0x000000 via QSPI and confirm UART prints `0xDEC0ADDE` (little-endian)
- Read offset 0x000004 and confirm it prints the correct image size

---

### Step 1.2 — Read the image header

**Goal:** Bootloader reads magic + size from flash before copying.

**Files:** `sw/simulate_flash.c`

Add to `main()`:
1. QSPI read 4 bytes from offset 0x000000 → check magic
2. QSPI read 4 bytes from offset 0x000004 → get image size in words
3. UART print both values
4. If magic wrong → print "BAD IMAGE" and halt (infinite loop)

**Validation:**
- UART shows correct magic and size
- If you corrupt the magic in spiflash.v the bootloader prints "BAD IMAGE"

---

### Step 1.3 — Full image copy loop

**Goal:** Bootloader copies the entire application binary from flash to SRAM.

**Blocker:** Step 1.2 done (you know the image size)

**Files:** `sw/simulate_flash.c`

Replace the single 4-byte read with a loop:
```
dst = 0x00110000
src = flash offset 0x00000C
for i in 0..num_words:
    read 4 bytes via QSPI → store to dst[i]
```

Key point: each iteration needs a fresh QSPI read command sequence
(opcode + address + mode byte + dummy + 4 bytes data).
The address increments by 4 each iteration.

**Files to also update:** `sw/link.ld` — create a second linker script
`sw/app_link.ld` with `ORIGIN = 0x00110000` for the application binary.

**Validation:**
- After copy loop, read back from 0x00110000..0x00110010 and print via UART
- Values should match what is in spiflash.v flash memory

---

### Step 1.4 — Create a minimal application binary

**Goal:** Have something to load — a real second binary the bootloader jumps to.

**Files:** Create `sw/app.c`

```c
// Minimal application — just prints something different so you know
// it is running, not the bootloader
void app_main() {
    uart_init();
    uart_print("APP RUNNING\n");
    while(1);
}
```

Compile separately with `app_link.ld` (origin 0x00110000).
Convert to raw binary: `riscv32-unknown-elf-objcopy -O binary app.elf app.bin`
Load `app.bin` into `dv/spiflash.v` flash memory starting at offset 0x00000C.
Write the header (magic, size) at offset 0x000000.

**Validation:**
- spiflash.v contains: header at 0x0, app binary at 0xC
- Bootloader reads size, copies, stops at correct word count

---

### Step 1.5 — Jump to application

**Goal:** After copy, transfer control to application.

**Files:** `sw/simulate_flash.c` — add at end of `main()`:

```c
// Cast destination address as function pointer and call
void (*app_entry)(void) = (void (*)(void))0x00110000;
app_entry();
```

**Validation:**
- UART output sequence:
  ```
  BOOTLOADER START
  MAGIC OK
  SIZE: 0x000000XX
  COPY DONE
  APP RUNNING        ← this line comes from the application binary
  ```
- If you see "APP RUNNING" the bootloader is complete end-to-end

**Phase 1 done when:** UART shows the full sequence above in simulation.

---

## PHASE 2 — RTL INTEGRATION (New Peripherals)

Goal: Add missing peripherals to the SoC so firmware has hardware to drive.
This phase is RTL work, not firmware. Firmware is blocked on this for Phase 3.

---

### Step 2.1 — Vendor rv_plic (Interrupt Controller)

**Goal:** Add RISC-V standard PLIC to receive IRQs from all peripherals.

**Source:** `hw/ip/rv_plic/rtl/` from OpenTitan commit `ddc6f61449`

**Files to copy into `vendor/lowrisc_ip/ip/rv_plic/`:**
- `rv_plic.sv`
- `rv_plic_reg_pkg.sv`
- `rv_plic_reg_top.sv`
- `rv_plic_gateway.sv`
- `rv_plic_target.sv`

**Integration in `rtl/soc_mod.sv`:**
- Instantiate `rv_plic` as a TL-UL device
- Connect all peripheral interrupt outputs (`intr_*`) to PLIC source inputs
- Connect PLIC IRQ output to Ibex `irq_external_i`
- Assign a base address (example: `0x40400000`)

**Validation:** Simulate — write to PLIC enable register via firmware, confirm
register reads back correctly via UART.

---

### Step 2.2 — Vendor rv_timer (RISC-V Timer)

**Goal:** Add CLINT-compatible hardware timer for `mtime`/`mtimecmp`.

**Source:** `hw/ip/rv_timer/rtl/` from OpenTitan commit `ddc6f61449`

**Files to copy into `vendor/lowrisc_ip/ip/rv_timer/`:**
- `rv_timer.sv`
- `rv_timer_reg_pkg.sv`
- `rv_timer_reg_top.sv`
- `rv_timer_core.sv`
- `rv_timer_ctrl.sv`

**Integration in `rtl/soc_mod.sv`:**
- Instantiate as TL-UL device
- Connect timer interrupt output to PLIC or directly to Ibex `irq_timer_i`
- Assign base address (example: `0x40500000`)

**Validation:** Write `mtime` and `mtimecmp` via firmware, confirm timer interrupt
fires (visible in simulation waveform on Ibex `irq_timer_i` pin).

---

### Step 2.3 — Vendor GPIO

**Goal:** Drive LEDs, read switches on FPGA board.

**Source:** `hw/ip/gpio/rtl/` from OpenTitan commit `ddc6f61449`

**Files to copy into `vendor/lowrisc_ip/ip/gpio/`:**
- `gpio.sv`
- `gpio_reg_pkg.sv`
- `gpio_reg_top.sv`

**Integration in `rtl/soc_mod.sv`:**
- Instantiate as TL-UL device
- Bring `cio_gpio_o` / `cio_gpio_i` to top-level ports
- Assign base address (example: `0x40600000`)

**Validation:** Write 0xFF to GPIO output register, confirm output pins toggle
in simulation waveform.

---

### Step 2.4 — Vendor rv_dm (JTAG Debugger)

**Goal:** Allow OpenOCD to load firmware at runtime without re-synthesizing.
This is what ibex-demo-system uses to avoid re-programming the bitstream for
every firmware change.

**Source:** This is PULP's `riscv-dbg` — already used by ibex-demo-system.
Clone: `https://github.com/pulp-platform/riscv-dbg`

**Files:** Copy `src/` directory into `vendor/pulp_riscv_dbg/`

**Integration in `rtl/soc_mod.sv`:**
- Instantiate `dm_top`
- Connect JTAG pins (TCK, TMS, TDI, TDO, TRST) to top-level ports
- Connect system bus access port to TL-UL fabric
- Connect debug request output to Ibex `debug_req_i`

**Validation:** On FPGA — connect OpenOCD, confirm `halt` command works.

---

### Step 2.5 — Update Address Map

**Goal:** Document all base addresses in one place.

Create `sw/soc.h` — single header with every peripheral base address:

```c
#define UART_BASE      0x80000000u
#define SPI_HOST_BASE  0x40300000u
#define RV_PLIC_BASE   0x40400000u
#define RV_TIMER_BASE  0x40500000u
#define GPIO_BASE      0x40600000u
#define SRAM_BASE      0x00100000u
#define APP_BASE       0x00110000u
```

**Validation:** Every driver file includes `soc.h` instead of hardcoding addresses.

---

### Step 2.6 — FPGA Synthesis (Arty A7 or your board)

**Goal:** Get the SoC running on real FPGA hardware, not just simulation.

**Files to create:**

`rtl/fpga/clkgen_xil7series.sv` — copy from ibex-demo-system:
- `PLLE2_ADV` takes 100 MHz board clock → outputs 50 MHz system clock
- Reset held until `LOCKED` goes high

`rtl/fpga/top_artya7.sv` — board wrapper:
- Instantiates `soc_mod` + `clkgen_xil7series`
- Maps board pins to SoC ports
- Ties off unused signals

`data/pins_artya7.xdc` — pin constraints:
- Clock pin, UART TX/RX, SPI pins, reset button, LEDs
- Must match your specific board's schematic

**Build:**
```bash
fusesoc --cores-root=. run --target=synth --setup --build your_soc
# or manually create Vivado project with all RTL files
```

**Validation:**
- Vivado: WNS ≥ 0 (timing passes)
- Program bitstream to FPGA
- Open serial terminal at 921600 baud
- UART shows "BOOTLOADER START" — hardware is alive

---

## PHASE 3 — BARE-METAL DRIVERS

Goal: Complete firmware drivers for every peripheral. This is the reference
implementation that Phase 4 (Zephyr) will port from.

Do this phase ON THE FPGA, not simulation. Real hardware catches real bugs.

---

### Step 3.1 — Trap Handler (Assembly)

**Goal:** Handle exceptions and interrupts from Ibex.

**Files:** Extend `sw/boot.S`

Minimum trap handler:
```asm
trap_vector:
    # Save all 32 registers to stack
    addi sp, sp, -128
    sw   ra,  0(sp)
    sw   t0,  4(sp)
    # ... all registers ...

    # Call C handler
    call trap_handler_c

    # Restore all registers
    lw   ra,  0(sp)
    # ...
    addi sp, sp, 128
    mret                # Return from trap
```

In `sw/boot.S` startup, set `mtvec`:
```asm
la   t0, trap_vector
csrw mtvec, t0
```

In C (`sw/trap.c`):
```c
void trap_handler_c() {
    uint32_t mcause;
    __asm__ volatile("csrr %0, mcause" : "=r"(mcause));
    // dispatch based on mcause
}
```

**Validation:**
- Trigger a deliberate exception (misaligned access)
- UART prints mcause value from trap handler
- System does not hang silently

---

### Step 3.2 — Timer Driver

**Goal:** `delay_ms(n)` works, timer interrupt fires.

**Files:** Create `sw/timer.c` / `sw/timer.h`

```c
#define RV_TIMER_BASE  0x40500000u
// Registers from rv_timer_reg_pkg.sv

void timer_init(uint32_t freq_hz);
void delay_ms(uint32_t ms);       // polling — spins on mtime
void timer_enable_irq(void);      // enable timer interrupt via mie CSR
```

**Validation:**
- `delay_ms(1000)` — LED blinks with 1 second period (measure with scope or
  count UART prints per second)
- Timer interrupt fires: UART prints "TIMER IRQ" once per second

---

### Step 3.3 — PLIC Driver

**Goal:** Route peripheral interrupts to Ibex and handle them in firmware.

**Files:** Create `sw/plic.c` / `sw/plic.h`

```c
void plic_init(void);
void plic_enable_irq(uint32_t source_id, uint32_t priority);
uint32_t plic_claim(void);         // read claim register
void plic_complete(uint32_t id);   // write complete register
```

PLIC claim/complete cycle must happen inside the external interrupt handler
in `trap.c`.

**Validation:**
- Enable UART RX interrupt via PLIC
- Send a byte over UART from your PC
- UART handler prints "RX IRQ: 0xXX" with the received byte
- No polling loop in main() — interrupt-driven

---

### Step 3.4 — GPIO Driver

**Goal:** Read and write GPIO pins.

**Files:** Create `sw/gpio.c` / `sw/gpio.h`

```c
void gpio_set_output(uint32_t pin_mask);
void gpio_write(uint32_t values);
uint32_t gpio_read(void);
void gpio_enable_irq(uint32_t pin_mask, uint8_t edge);
```

**Validation:**
- Write 0x01 to GPIO → LED 0 on FPGA lights up
- Toggle GPIO every 500ms → LED blinks visibly

---

### Step 3.5 — UART RX Driver (Interrupt-driven)

**Goal:** Receive bytes without polling.

**Files:** Extend existing UART driver

```c
// Ring buffer
#define UART_RX_BUF_SIZE 64
void uart_rx_enable_irq(void);
int  uart_getc(void);        // returns -1 if buffer empty
```

**Validation:**
- Type characters on PC serial terminal
- Firmware echoes them back (interrupt-driven echo)
- No characters lost at 921600 baud

---

### Step 3.6 — SPI Interrupt-driven Mode

**Goal:** Free CPU during SPI transfers.

**Files:** Extend `sw/simulate_flash.c` → refactor into `sw/spi.c` / `sw/spi.h`

Add interrupt-based completion instead of polling `spi_wait_ready()`.
SPI Host has a `spi_event` interrupt output — wire it to PLIC.

**Validation:**
- SPI read completes via interrupt
- CPU can do other work (e.g., blink LED) while SPI transfer is in progress

---

### Step 3.7 — I2C Driver (if i2c vendored)

**Files:** Create `sw/i2c.c` / `sw/i2c.h`

Standard I2C API:
```c
void i2c_init(uint32_t speed_hz);
int  i2c_write(uint8_t addr, const uint8_t *buf, uint32_t len);
int  i2c_read(uint8_t addr, uint8_t *buf, uint32_t len);
```

**Validation:** Read WHO_AM_I register from any I2C sensor on your board.

---

**Phase 3 done when:** All drivers validated on real FPGA. You now have a
complete bare-metal firmware reference for every peripheral in your SoC.

---

## PHASE 4 — ZEPHYR BSP

Goal: Run Zephyr RTOS on your SoC. Use validated Phase 3 driver knowledge
to write the BSP. Do not guess register values — copy from validated drivers.

---

### Step 4.1 — Set Up West Workspace

**Goal:** Get Zephyr build environment working.

```bash
pip install west
west init zephyr-workspace
cd zephyr-workspace
west update
west zephyr-export
pip install -r zephyr/scripts/requirements.txt
```

**Validation:** `west build -b qemu_riscv32 samples/hello_world` builds and runs.

---

### Step 4.2 — Create SoC Directory

**Goal:** Tell Zephyr about your RISC-V SoC.

**Files to create:**
```
zephyr/soc/riscv/marno_soc/
├── CMakeLists.txt
├── Kconfig.soc
├── Kconfig.defconfig
└── soc.h                  ← base addresses, same as sw/soc.h
```

`Kconfig.soc`:
```kconfig
config SOC_MARNO
    bool "Marno SoC (Ibex RISC-V)"
    select RISCV
    select RISCV_ISA_RV32I
    select RISCV_ISA_EXT_M
    select RISCV_ISA_EXT_C
    select RISCV_GP
```

---

### Step 4.3 — Create Board Directory

**Files to create:**
```
zephyr/boards/riscv/marno_fpga/
├── CMakeLists.txt
├── Kconfig.board
├── Kconfig.defconfig
├── marno_fpga.dts          ← most important file
├── marno_fpga_defconfig
└── board.cmake
```

---

### Step 4.4 — Write Device Tree

**Goal:** Describe all hardware to Zephyr. Base addresses come from `sw/soc.h`.
IRQ numbers come from your PLIC wiring in `soc_mod.sv`.

`marno_fpga.dts`:
```dts
/dts-v1/;

/ {
    #address-cells = <1>;
    #size-cells = <1>;
    compatible = "marno,fpga";

    cpus {
        #address-cells = <1>;
        #size-cells = <0>;
        cpu0: cpu@0 {
            compatible = "lowrisc,ibex", "riscv";
            riscv,isa = "rv32imc";
            reg = <0>;
        };
    };

    sram: memory@100000 {
        compatible = "mmio-sram";
        reg = <0x00100000 0x20000>;
    };

    plic: interrupt-controller@40400000 {
        compatible = "sifive,plic-1.0.0";
        reg = <0x40400000 0x4000000>;
        #interrupt-cells = <2>;
        interrupt-controller;
        riscv,max-priority = <7>;
        riscv,ndev = <32>;
    };

    uart0: uart@80000000 {
        compatible = "lowrisc,opentitan-uart";
        reg = <0x80000000 0x1000>;
        interrupts = <1 1>;
        interrupt-parent = <&plic>;
        current-speed = <921600>;
        status = "okay";
    };

    spi0: spi@40300000 {
        compatible = "lowrisc,opentitan-spi";
        reg = <0x40300000 0x1000>;
        interrupts = <2 1>;
        interrupt-parent = <&plic>;
        status = "okay";
    };

    gpio0: gpio@40600000 {
        compatible = "lowrisc,opentitan-gpio";
        reg = <0x40600000 0x1000>;
        interrupts = <3 1>;
        interrupt-parent = <&plic>;
        gpio-controller;
        #gpio-cells = <2>;
        status = "okay";
    };

    timer0: timer@40500000 {
        compatible = "lowrisc,opentitan-timer";
        reg = <0x40500000 0x1000>;
        interrupts = <4 1>;
        interrupt-parent = <&plic>;
        status = "okay";
    };
};
```

**Validation:** `west build` produces no DTS errors.

---

### Step 4.5 — Port UART Driver to Zephyr API

**Goal:** Implement Zephyr's `uart_driver_api` using your validated register sequences.

**File:** `drivers/serial/uart_lowrisc_opentitan.c`

You already know the exact register writes from Phase 3. Wrap them in Zephyr's API:
```c
static int marno_uart_poll_out(const struct device *dev, unsigned char c) {
    // your uart_putc() logic here, using Zephyr device config for base address
}
static int marno_uart_init(const struct device *dev) {
    // your uart_init() logic here
}

static const struct uart_driver_api marno_uart_api = {
    .poll_in  = marno_uart_poll_in,
    .poll_out = marno_uart_poll_out,
};
```

Note: Zephyr may already have `uart_lowrisc_opentitan` — check
`drivers/serial/` before writing from scratch.

**Validation:** `west build -b marno_fpga samples/hello_world` — UART prints
"Hello World!" via Zephyr's printk.

---

### Step 4.6 — Port SPI Driver to Zephyr API

**File:** `drivers/spi/spi_lowrisc_opentitan.c`

Implement `spi_driver_api`:
- `transceive()` — your spi_send_command() + spi_recieve_command() wrapped
- Use Zephyr SPI config struct for speed, mode

**Validation:** `samples/drivers/spi_flash` works with your SPI flash chip.

---

### Step 4.7 — Timer / System Clock

**Goal:** Zephyr needs a system tick for `k_sleep()`, timeouts, scheduling.

Zephyr's `CONFIG_RISCV_MACHINE_TIMER` uses standard `mtime`/`mtimecmp` CSRs.
Your `rv_timer` implements exactly this. Set in defconfig:
```
CONFIG_RISCV_MACHINE_TIMER=y
CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC=50000000
```

**Validation:** `k_sleep(K_MSEC(1000))` sleeps exactly 1 second.

---

### Step 4.8 — Zephyr Hello World End-to-end

**Validation checklist:**
- [ ] `west build -b marno_fpga samples/hello_world` builds
- [ ] Flash binary via OpenOCD / JTAG
- [ ] UART shows "Hello World!"
- [ ] `k_sleep(K_MSEC(500))` blinks an LED at correct rate
- [ ] `CONFIG_SHELL=y` — Zephyr shell accessible over UART

**Phase 4 done when:** Zephyr shell is running on your FPGA.

---

## PHASE 5 — INTEGRATION

Goal: Bootloader loads a Zephyr image from flash. This is the production flow.

---

### Step 5.1 — Flash Partition Layout

Define flash regions in the DTS:
```dts
flash_partition: partitions {
    compatible = "fixed-partitions";
    boot_partition: partition@0 {
        label = "bootloader";
        reg = <0x000000 0x010000>;  /* 64 KB for bootloader */
    };
    slot0_partition: partition@10000 {
        label = "image-0";
        reg = <0x010000 0x070000>;  /* 448 KB for application */
    };
};
```

Update bootloader to read application from offset `0x010000` instead of `0x00000C`.

---

### Step 5.2 — Bootloader Loads Zephyr

1. Compile Zephyr application → `zephyr.bin`
2. Write header (magic + size) at flash offset `0x010000`
3. Write `zephyr.bin` at flash offset `0x010010`
4. Bootloader reads header, copies Zephyr to `0x00110000`
5. Bootloader jumps → Zephyr boots

**Final validation:**
```
BOOTLOADER START
MAGIC OK
SIZE: 0x0001XXXX
COPY DONE
*** Booting Zephyr OS ***
Hello World! marno_fpga
```

---

## QUICK REFERENCE

### What needs assembly?
Only `sw/boot.S` — trap vector entry/exit (save/restore 32 regs, `mret`).
Everything else is C.

### What needs linker work?
| Script | For | Origin |
|--------|-----|--------|
| `sw/link.ld` | Bootloader | `0x00100000` |
| `sw/app_link.ld` | Bare-metal app | `0x00110000` |
| Zephyr auto-generates | Zephyr image | `0x00110000` |

### Address map (target state)
| Peripheral | Base |
|-----------|------|
| SRAM | `0x00100000` |
| SPI Host | `0x40300000` |
| UART | `0x80000000` |
| RV_PLIC | `0x40400000` |
| RV_TIMER | `0x40500000` |
| GPIO | `0x40600000` |

### Phase dependencies
```
Phase 1 (bootloader sim)
    └─► Phase 2 (RTL + FPGA synthesis) ──► Phase 3 (bare-metal on FPGA)
                                                └─► Phase 4 (Zephyr BSP)
                                                        └─► Phase 5 (integration)
```

Phase 1 can be completed entirely in simulation.
Phases 2–5 require real FPGA hardware.
