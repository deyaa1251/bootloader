# From Hardware to Zephyr — Complete Flow

## The Big Picture

Two repositories work together to run Zephyr on the karam SoC:

```
/home/omen/firmware          ← RTL + Verilator sim (the "hardware")
/home/omen/zephyrproject2    ← Zephyr RTOS (the "software")
```

The hardware repo defines the silicon — what peripherals exist, what addresses they live at, how interrupts are wired. The Zephyr repo defines the software that runs on that silicon — drivers, kernel, shell. They are connected through one contract: **the address map and interrupt numbering must match exactly between both repos.**

If a register is at `0x80000000` in the RTL, it must be at `0x80000000` in the DTS. If UART tx_watermark is wired to PLIC source 1 in the RTL, it must be declared as interrupt source 1 in the DTS. There is no negotiation — a mismatch means silence or a crash.

---

## Part 1 — What Was Done in the Hardware Repo

### 1.1 Starting Point

The original karam SoC (`rtl/soc_mod.sv`) had:
- Ibex RV32IMC CPU
- UART (OpenTitan IP, at `0x80000000`)
- SPI Host (OpenTitan IP, at `0x40300000`)
- SRAM (128KB at `0x100000`)
- TL-UL crossbar connecting them

What it was **missing** for Zephyr to work:
- No rv_timer → Zephyr kernel needs a machine timer for scheduling
- No rv_plic → Zephyr needs an interrupt controller to receive UART interrupts
- UART interrupt signals were left unconnected (`open`) → no interrupt-driven I/O possible

### 1.2 Adding rv_timer

The rv_timer is OpenTitan's RISC-V machine timer IP. It provides the `mtime` and `mtimecmp` registers that the RISC-V spec defines for timer interrupts. Zephyr's scheduler uses these for preemption and `k_sleep`.

**Step 1**: Declare the TL-UL signal wires in `soc_mod.sv`:
```systemverilog
tlul_pkg::tl_h2d_t tl_rv_timer_h2d;
tlul_pkg::tl_d2h_t tl_rv_timer_d2h;
logic irq_timer;
```

**Step 2**: Instantiate the IP:
```systemverilog
rv_timer u_rv_timer (
    .clk_i,
    .rst_ni,
    .tl_i  (tl_rv_timer_h2d),
    .tl_o  (tl_rv_timer_d2h),
    .alert_rx_i ('0),
    .alert_tx_o (  ),
    .intr_timer_expired_hart0_timer0_o (irq_timer)
);
```

**Step 3**: Connect `irq_timer` to Ibex's timer interrupt input:
```systemverilog
.irq_timer_i (irq_timer),
```

**Step 4**: Add rv_timer as a device on the TL-UL crossbar at address `0x40500000`:
- Updated `xbar_main.sv` with a new device port
- Updated `tl_main_pkg.sv` with the address decode entry

**Address assigned**: `0x40500000`
- `mtime` register: `0x40500110`
- `mtimecmp` register: `0x40500118`

These specific offsets matter — they go directly into the Zephyr DTS.

### 1.3 Adding rv_plic

The rv_plic is OpenTitan's Platform-Level Interrupt Controller. It aggregates multiple interrupt sources and presents a single `irq_o` signal to Ibex's external interrupt input. Zephyr's PLIC driver (SiFive-compatible) manages priority, enable, and claim/complete registers.

**Step 1**: Declare signals:
```systemverilog
tlul_pkg::tl_h2d_t tl_rv_plic_h2d;
tlul_pkg::tl_d2h_t tl_rv_plic_d2h;
logic irq_plic;
logic msip_plic;
```

**Step 2**: Declare UART interrupt signals (previously left open):
```systemverilog
logic intr_uart_tx_watermark;
logic intr_uart_rx_watermark;
logic intr_uart_tx_done;
logic intr_uart_rx_overflow;
logic intr_uart_rx_frame_err;
logic intr_uart_rx_break_err;
logic intr_uart_rx_timeout;
logic intr_uart_rx_parity_err;
logic intr_uart_tx_empty;
```

**Step 3**: Connect UART interrupt outputs (previously `open`):
```systemverilog
uart u_uart (
    ...
    .intr_tx_watermark_o  (intr_uart_tx_watermark),
    .intr_rx_watermark_o  (intr_uart_rx_watermark),
    .intr_tx_done_o       (intr_uart_tx_done),
    .intr_rx_overflow_o   (intr_uart_rx_overflow),
    .intr_rx_frame_err_o  (intr_uart_rx_frame_err),
    .intr_rx_break_err_o  (intr_uart_rx_break_err),
    .intr_rx_timeout_o    (intr_uart_rx_timeout),
    .intr_rx_parity_err_o (intr_uart_rx_parity_err),
    .intr_tx_empty_o      (intr_uart_tx_empty)
);
```

**Step 4**: Instantiate rv_plic and wire interrupt sources:
```systemverilog
rv_plic u_rv_plic (
    .clk_i,
    .rst_ni,
    .tl_i       (tl_rv_plic_h2d),
    .tl_o       (tl_rv_plic_d2h),
    .intr_src_i ({176'b0,           // sources 10-185: unused
                  intr_uart_tx_empty,      // source 9
                  intr_uart_rx_parity_err, // source 8
                  intr_uart_rx_timeout,    // source 7
                  intr_uart_rx_break_err,  // source 6
                  intr_uart_rx_frame_err,  // source 5
                  intr_uart_rx_overflow,   // source 4
                  intr_uart_tx_done,       // source 3
                  intr_uart_rx_watermark,  // source 2
                  intr_uart_tx_watermark,  // source 1
                  1'b0}),                  // source 0: reserved
    .irq_o      (irq_plic),
    .irq_id_o   ( ),
    .msip_o     (msip_plic),
    .alert_rx_i (prim_alert_pkg::ALERT_RX_DEFAULT),
    .alert_tx_o ( )
);
```

**Step 5**: Connect PLIC outputs to Ibex:
```systemverilog
.irq_external_i (irq_plic),
.irq_software_i (msip_plic),
```

**Address assigned**: `0x48000000`

**PLIC interrupt source numbering** — this is the critical contract with Zephyr:

| PLIC Source # | Signal |
|---|---|
| 0 | Tied to 0 (RISC-V spec: source 0 is reserved) |
| 1 | `intr_uart_tx_watermark` |
| 2 | `intr_uart_rx_watermark` |
| 3 | `intr_uart_tx_done` |
| 4 | `intr_uart_rx_overflow` |
| 5 | `intr_uart_rx_frame_err` |
| 6 | `intr_uart_rx_break_err` |
| 7 | `intr_uart_rx_timeout` |
| 8 | `intr_uart_rx_parity_err` |
| 9 | `intr_uart_tx_empty` |

These exact numbers go into the DTS `interrupts` property. If source 1 is tx_watermark in the RTL, the DTS must say `interrupts = <1 1>` for tx_watermark.

### 1.4 The SRAM Bug and Fix

**Bug**: The original SRAM depth calculation was:
```systemverilog
localparam SramAddrWidth = $clog2(MemSize) - AddrOffset;
// Depth was: 2 ** (SramAddrWidth - AddrOffset)  ← AddrOffset subtracted TWICE
```

This made the SRAM appear as 32KB instead of 128KB. The symptom: addresses `0x100000` and `0x110000` aliased to the same physical words, so the bootloader's source and destination overlapped and the copied code was corrupt.

**Fix**:
```systemverilog
localparam SramAddrWidth = $clog2(MemSize) - AddrOffset;
// Depth is simply:
Depth = 2 ** SramAddrWidth   // correct — AddrOffset already subtracted in SramAddrWidth
```

### 1.5 The uartdpi Fix in the Testbench

The Verilator testbench (`dv/top_verilator.sv`) uses the `uartdpi` C model to expose UART as a PTY device. The original `uartdpi.c` had a bug: after calling `ttyname_r()` to get the PTY name, it did not close the slave file descriptor. This meant `screen` could not open the PTY — the slave fd was already held open.

**Fix** in `vendor/lowrisc_ip/dv/dpi/uartdpi/uartdpi.c`:
```c
// After ttyname_r(), immediately close the slave fd
close(ctx->device);
// Remove duplicate close() in uartdpi_close()
```

Without this fix, `screen /dev/pts/X` hangs with a permission error and no UART output is visible even if the SoC is working correctly.

---

## Part 2 — What Was Done in the Zephyr Repo

### 2.1 The Three Zephyr Files That Define a Board

After the RTL changes were made, the Zephyr side needed to describe the same hardware. Three files are the core of any Zephyr board port:

**`karam.dts`** — describes the hardware in device tree syntax. This is the single source of truth for base addresses, interrupt numbers, clock frequencies, and which drivers to use.

**`karam_defconfig`** — selects which Zephyr features and drivers to enable by default for this board.

**`soc/TheFifth/karam/Kconfig.defconfig`** — sets the critical `MAX_IRQ_PER_AGGREGATOR` value.

### 2.2 The Device Tree — Translating RTL to DTS

Every decision made in the RTL shows up here as a number. This is where the two repos meet.

```dts
/dts-v1/;

/ {
    chosen {
        zephyr,console    = &uart0;
        zephyr,shell-uart = &uart0;
        zephyr,sram       = &sram0;
    };

    /* SRAM at 0x100000, 128KB */
    sram0: memory@100000 {
        compatible = "mmio-sram";
        reg = <0x100000 0x20000>;
    };

    soc {
        compatible = "simple-bus";
        ranges;
        #address-cells = <1>;
        #size-cells = <1>;

        /*
         * PLIC at 0x48000000
         * matches: rv_plic instantiated in soc_mod.sv, xbar decode
         * riscv,ndev = 186 matches the rv_plic IP configuration
         */
        plic: interrupt-controller@48000000 {
            compatible = "sifive,plic-1.0.0";
            reg = <0x48000000 0x4000000>;
            #interrupt-cells = <2>;
            interrupt-controller;
            riscv,max-priority = <7>;
            riscv,ndev = <186>;
        };

        /*
         * rv_timer mtime at 0x40500110, mtimecmp at 0x40500118
         * These offsets come from rv_timer IP register map
         * base address 0x40500000 + mtime offset 0x110
         */
        mtimer: timer@40500110 {
            compatible = "riscv,machine-timer";
            reg = <0x40500110 0x8>, <0x40500118 0x8>;
        };

        /*
         * UART at 0x80000000
         * interrupts = <1 1>, <2 1>
         *   → source 1 = tx_watermark (matches PLIC wiring in soc_mod.sv)
         *   → source 2 = rx_watermark (matches PLIC wiring in soc_mod.sv)
         *   → priority 1 for both
         */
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

**Reading this DTS:**
- Every `reg = <base size>` matches an address in the RTL xbar
- Every `interrupts = <source priority>` matches a PLIC source number from the RTL
- `compatible` strings map to Zephyr driver files
- `clock-frequency` must match the actual simulation clock

### 2.3 The Defconfig — Selecting Drivers

```kconfig
CONFIG_RISCV=y
CONFIG_SOC_SERIES_KARAM=y

# Tell the kernel the clock speed (must match DTS clock-frequency)
CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC=50000000

# Enable UART driver
CONFIG_SERIAL=y
CONFIG_UART_OPENTITAN=y
CONFIG_UART_INTERRUPT_DRIVEN=y

# Enable PLIC interrupt controller driver
CONFIG_RISCV_HAS_PLIC=y

# Enable shell
CONFIG_SHELL=y
CONFIG_SHELL_BACKEND_SERIAL=y
CONFIG_SHELL_BACKEND_SERIAL_API_INTERRUPT_DRIVEN=y
```

When `CONFIG_UART_OPENTITAN=y` is set, CMake finds this in `drivers/serial/CMakeLists.txt`:
```cmake
zephyr_library_sources_ifdef(CONFIG_UART_OPENTITAN uart_opentitan.c)
```
And includes `uart_opentitan.c` in the build. Every driver follows this same pattern.

### 2.4 The Critical Kconfig: MAX_IRQ_PER_AGGREGATOR

This single value caused the most confusing failures during bring-up.

**What it does**: Zephyr's PLIC driver allocates an internal table indexed by interrupt source number. If `MAX_IRQ_PER_AGGREGATOR` is smaller than the highest source number used, the table is too small and any interrupt triggers `z_irq_spurious` — which panics the kernel immediately with no useful message.

**The default value is 0.** This means without explicitly setting it, every single interrupt panics the system.

**Fix** in `soc/TheFifth/karam/Kconfig.defconfig`:
```kconfig
config MAX_IRQ_PER_AGGREGATOR
    default 187
```

Must be at least `riscv,ndev + 1` = 187.

### 2.5 The Interrupt-Driven UART Driver

The upstream `uart_opentitan.c` was polling-only. Polling works for bare-metal programs but is incompatible with Zephyr's shell, which requires the UART driver to call a callback when data arrives or when the TX buffer has space.

**What polling looks like:**
```c
// CPU spins here doing nothing else
while (STATUS & RXEMPTY) {}
byte = RDATA;
```

**What interrupt-driven looks like:**
```c
// CPU continues doing other work
// When RX data arrives, hardware fires an interrupt
// PLIC routes it to Ibex irq_external_i
// Zephyr ISR dispatcher calls uart_opentitan_isr()
// ISR reads the byte and calls the shell callback
```

**Key additions to the driver:**

1. `uart_opentitan_data` struct — holds the registered callback per device instance
2. `uart_opentitan_isr` — called by Zephyr when the PLIC signals a UART interrupt
3. `fifo_fill` / `fifo_read` — write/read bytes to/from hardware FIFOs
4. `irq_tx_enable` / `irq_rx_enable` — write to UART INTR_ENABLE register
5. `irq_callback_set` — lets the shell register its callback

**The level-triggered interrupt problem:**

OpenTitan's tx_watermark interrupt is LEVEL-triggered. This means the interrupt signal stays HIGH as long as the TX FIFO has space below the watermark. If the ISR returns without disabling the interrupt, the PLIC immediately re-asserts it and the ISR fires again in an infinite loop.

The fix: disable the interrupt at the start of the ISR before calling the callback:
```c
static void uart_opentitan_isr(const struct device *dev)
{
    uart_opentitan_irq_tx_disable(dev);   // ← must do this first
    if (data->cb) {
        data->cb(dev, data->cb_data);     // shell callback re-enables if needed
    }
}
```

**The IRQ registration macro** — registers the ISR for both PLIC sources:
```c
IRQ_CONNECT(DT_INST_IRQ_BY_IDX(n, 0, irq),   // source 1: tx_watermark
            DT_INST_IRQ_BY_IDX(n, 0, priority),
            uart_opentitan_isr,
            DEVICE_DT_INST_GET(n), 0);

IRQ_CONNECT(DT_INST_IRQ_BY_IDX(n, 1, irq),   // source 2: rx_watermark
            DT_INST_IRQ_BY_IDX(n, 1, priority),
            uart_opentitan_isr,
            DEVICE_DT_INST_GET(n), 0);
```

`DT_INST_IRQ_BY_IDX(n, 0, irq)` reads the first `interrupts` entry from the DTS — which is `<1 1>` — and extracts the IRQ number `1`. This is how the DTS interrupt numbers flow into the driver code.

---

## Part 3 — The Complete Flow From Source to Running Shell

```
Hardware Repo                          Zephyr Repo
─────────────────────────────────────────────────────────────────

rtl/soc_mod.sv                         boards/TheFifth/karam/
  - Ibex CPU                    ←→       karam.dts
  - UART @ 0x80000000                      uart0: serial@80000000
  - rv_timer @ 0x40500000                  mtimer: timer@40500110
  - rv_plic @ 0x48000000                   plic: interrupt-controller@48000000
  - PLIC source 1 = tx_watermark           interrupts = <1 1>, <2 1>
  - SRAM @ 0x100000 (128KB)                sram0: memory@100000

dv/top_verilator.sv                    soc/TheFifth/karam/
  - uartdpi → /dev/pts/X        ←→       Kconfig.defconfig
  - Verilator sim binary                   MAX_IRQ_PER_AGGREGATOR = 187

                                       drivers/serial/
                                         uart_opentitan.c
                                           interrupt-driven ISR
                                           level-triggered fix
```

**Build and run sequence:**

```bash
# Step 1: Build Zephyr for karam
cd /home/omen/zephyrproject2/zephyr
west build -b karam samples/subsys/shell/shell_module -d build_karam_shell

# Step 2: Run Verilator sim with the Zephyr ELF
cd /home/omen/firmware
./build/marno_soc_main_0/sim-verilator/Vtop_verilator \
  -E /home/omen/zephyrproject2/zephyr/build_karam_shell/zephyr/zephyr.elf \
  -c 50000000

# Step 3: Connect to UART PTY (number printed by sim at startup)
screen /dev/pts/3

# Step 4: Use the shell
uart:~$ help
uart:~$ kernel threads
uart:~$ devmem 0x80000014      # read UART STATUS register live
uart:~$ kernel reboot cold
```

---

## Part 4 — The Address Map Contract

This table is the source of truth shared between both repos. Any mismatch between the RTL and the DTS causes silence or a crash.

| Peripheral | RTL Instantiation | xbar Address | DTS Node |
|---|---|---|---|
| UART0 | `uart u_uart` | `0x80000000` | `uart0: serial@80000000` |
| SPI Host | `spi_host spi_host` | `0x40300000` | (no Zephyr driver yet) |
| rv_timer | `rv_timer u_rv_timer` | `0x40500000` | `mtimer: timer@40500110` |
| rv_plic | `rv_plic u_rv_plic` | `0x48000000` | `plic: interrupt-controller@48000000` |
| SRAM | `prim_ram_2p u_ram` | `0x100000` | `sram0: memory@100000` |
| rv_dm (debug) | `rv_dm u_rv_dm` | `0x00010000` | (no DTS node — GDB connects directly) |

---

## Part 5 — What to Do When Something Breaks

### No UART output at all
1. Check uartdpi PTY fix is applied in `vendor/lowrisc_ip/dv/dpi/uartdpi/uartdpi.c`
2. Check UART interrupt signals are connected (not left `open`) in `soc_mod.sv`
3. Check `MAX_IRQ_PER_AGGREGATOR = 187` in Kconfig.defconfig

### Shell prompt appears but input does nothing
1. Confirm `CONFIG_SHELL_BACKEND_SERIAL_API_INTERRUPT_DRIVEN=y`
2. Check rx_watermark (source 2) is connected to PLIC and in DTS

### System panics on first interrupt
1. `MAX_IRQ_PER_AGGREGATOR` is too small — increase to 187

### UART output appears but then system hangs
1. tx_watermark level-triggered loop — check ISR disables interrupt before returning

### Build fails with "CONFIG_UART_OPENTITAN not found"
1. `CONFIG_UART_OPENTITAN=y` missing from `karam_defconfig`
2. Or driver not added to `drivers/serial/CMakeLists.txt`
