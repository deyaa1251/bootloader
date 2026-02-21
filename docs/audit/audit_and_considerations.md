# Audit Report — Considerations Before Production

This document covers three things:
1. What still needs to be resolved before this design is production-ready
2. A detailed opinion on `top_verilator.sv` as a testbench
3. A detailed explanation of `spiflash.v`'s role

---

## Part 1 — Open Items: What Is Not Production-Ready

### 1.1 CS Timing Parameters Are Placeholders

**File:** `sw/hello_world.c`
**Location:** `SPI_CSNIDLE`, `SPI_CSNTRAIL`, `SPI_CSNLEAD` all set to `0xF`

```c
#define SPI_CSNIDLE   (0xF)  // maximum value — placeholder
#define SPI_CSNTRAIL  (0xF)
#define SPI_CSNLEAD   (0xF)
```

`0xF` is the maximum value for each field (15 SPI clock periods).
At 1 MHz SPI this is 15 µs of CS idle/lead/trail — enormous.
These values were set conservatively to avoid timing failures during debugging.

**What must happen before production:**
Open the datasheet of the actual target flash device.
Find the following timing specifications:
- `tCSH` → minimum CS deassert time (idle between transactions) → CSNIDLE
- `tCSL` or `tCSSH` → CS setup time before SCK → CSNLEAD
- `tCSHH` or `tCHSL` → CS hold time after last SCK edge → CSNTRAIL

Convert each from nanoseconds to SPI clock periods:
`N = ceil(t_spec_ns / T_SPI_CLK_ns)`

For example, if SPI_CLK = 1 MHz (T = 1000 ns) and tCSH = 50 ns:
`CSNIDLE = ceil(50/1000) = 1`

Using the maximum (0xF) is not wrong in terms of correctness,
but it wastes time between transactions. On a time-critical boot path
it could matter. More importantly, it shows the timing was never properly
analysed against a real device.

---

### 1.2 SPI Timing Not Verified — `--no-timing` Suppresses All Delays

**File:** `soc.core`
**Location:** `verilator_options: - "--no-timing"`

The `spiflash.v` model uses `#1` delays to simulate real SPI behaviour:
```verilog
assign #1 io0_delayed = io0;   // 1 ns MOSI propagation delay
assign #1 io1 = io1_oe ? io1_dout : 1'bz;  // 1 ns MISO output delay
```

These delays model the fact that a real flash device:
- Samples MOSI 1 ns before the SCK rising edge (setup time)
- Drives MISO 1 ns after the SCK falling edge (access time)

With `--no-timing`, all `#1` delays are zero. The model and the
SPI host exchange data in the same simulation timestep with no
propagation delay. SPI setup and hold violations cannot be detected.

**What must happen before production:**
Remove `--no-timing` and switch to `--timing`.
Resolve any resulting compilation errors in `spiflash.v`.
Run timing-aware simulation to confirm the SPI host's clock phase
and divider settings produce valid setup/hold margins for the target flash.

---

### 1.3 SRAM Has No ECC

**File:** `rtl/soc_mod.sv`
**Location:** `tlul_adapter_sram` instantiation

```sv
tlul_adapter_sram #(
    .SramAw           ( SramAddrWidth - AddrOffset ),
    .EnableRspIntgGen ( 0 )                          // ECC disabled
) sram_a_device_adapter ...
```

`EnableRspIntgGen = 0` means the SRAM response path generates no
integrity bits. A single-bit flip in SRAM (from cosmic ray, voltage glitch,
or process variation) will be fetched and executed without detection.

The OpenTitan architecture provides ECC and integrity checking on all
memory paths. These are disabled here.

**What must happen before production:**
Enable integrity generation (`EnableRspIntgGen = 1`) and ensure the
ibex `data_rdata_intg_i` input processes the integrity bits correctly.
The ibex `instr_rdata_intg_i` is currently tied to `'0` — same issue
for the instruction fetch path.

---

### 1.4 No Watchdog Timer

**File:** `rtl/soc_mod.sv`

No watchdog timer is instantiated. If firmware hangs (infinite loop,
deadlock, SPI stuck) there is no hardware mechanism to reset the system.
In production embedded devices a watchdog is non-negotiable.

---

### 1.5 SRAM Scrambling Disabled

**File:** `rtl/soc_mod.sv`
```sv
.scramble_key_valid_i ('0),
.scramble_key_i       ('0),
.scramble_nonce_i     ('0),
```

The ibex supports SRAM address/data scrambling for security.
All scrambling inputs are tied to zero. Sensitive data (keys, secrets)
stored in SRAM are readable in plaintext from the physical SRAM array.

---

### 1.6 ELF Has RWX Segment — Linker Script Issue

**File:** `sw/link.ld`

Observed at build time:
```
warning: hello_world.elf has a LOAD segment with RWX permissions
```

The linker script places `.text`, `.rodata`, `.data`, and `.bss` all in
a single RAM region without separating executable and writable sections.
This means:
- Code is writable — a stack overflow or buffer overrun can overwrite instructions.
- Data is executable — an attacker injecting shellcode into the data section
  can execute it.

In a real secure system, code and data must be in separate regions with
appropriate permissions. The ibex can enforce W^X through PMP (Physical
Memory Protection) registers, but PMP is not configured in this firmware.

---

### 1.7 No Error Recovery on SPI Failure

**File:** `sw/hello_world.c`

```c
if (errs) {
    uart_out(..., 'E');
    print_hex32(errs);
    while (1) {}   // halt forever
}
```

The current error handling halts the CPU. In a production system, SPI
errors need classification and recovery:
- CMDBUSY error → wait and retry
- OVERFLOW/UNDERFLOW → flush FIFOs and retry
- Persistent errors → escalate to system reset or alert handler

---

### 1.8 No Interrupt Usage — Pure Polling

**File:** `sw/hello_world.c`

All SPI and UART operations use busy-wait polling.
`spi_wait_ready()` spins the CPU. `uart_out()` spins on TXFULL.
In a real system this wastes power and prevents concurrent work.
The SPI host supports interrupt-driven operation via INTR_ENABLE and
the OpenTitan alert/event system — none of which is configured.

---

### 1.9 spiflash.v Default Firmware Path Is Silently Wrong

**File:** `dv/spiflash.v`
```verilog
if (!$value$plusargs("firmware=%s", firmware_file))
    firmware_file = "firmware.hex";
$readmemh(firmware_file, memory);
```

If `+firmware=` is not passed, the model loads from `firmware.hex`
in the current working directory. If that file is stale, wrong, or
absent, the flash contains garbage or zeros with no error message.

**Recommendation:** Make the `+firmware=` plusarg mandatory — error
out if it is not provided, rather than silently falling back.

---

## Part 2 — Opinion on `top_verilator.sv`

`top_verilator.sv` is the simulation testbench top module.
Here is a detailed technical assessment.

### What it does well

**Correct SPI tristate modelling:**
```sv
wire spi_io0 = spi_sd_en_o[0] ? spi_sd_o[0] : 1'bz;
```
The tristate handling for io0, io2, io3 (host-driven lines) is correct.
When the SPI host output-enables a lane, it drives the value; otherwise
it goes high-Z. The MISO line (io1) is driven by the spiflash model and
read back by the SPI host through `spi_sd_i[1]`. This accurately models
bidirectional SPI bus behaviour.

**Correct bundle reconstruction:**
```sv
assign spi_sd_i = {spi_io3, spi_io2, spi_io1, spi_io0};
```
The SPI host's `cio_sd_i[3:0]` is built from individual io wires in the
correct order. io1 (MISO) feeds into bit 1 of the input bundle. This
matches the SPI host IP's expectation.

**UART DPI integration is clean:**
```sv
uartdpi #(
    .BAUD ( 921_600    ),
    .FREQ ( 50_000_000 )
) u_uartdpi (...);
```
The baud rate and clock frequency parameters are explicit constants.
These must stay consistent with `hello_world.c`'s `BAUD_RATE` and
`SYSCLK_FREQ` macros — they are not automatically linked.

**Performance counter export:**
```sv
export "DPI-C" function mhpmcounter_get;
```
The testbench exports ibex performance counters via DPI-C.
This is good practice — it allows host-side C++ code to extract
branch misprediction counts, instruction counts, etc. at end-of-sim.

---

### What is missing or incorrect

**1. `spi_csb_en_o` and `spi_sck_en_o` are wired but not used to gate**

```sv
logic spi_csb_en_o;   // declared, received from SoC...
logic spi_sck_en_o;   // but neither is used to gate the signals to spiflash

spiflash u_spiflash (
    .csb (spi_csb_o),   // ← directly connected, no OE gating
    .clk (spi_sck_o),   // ← directly connected, no OE gating
    ...
```

In real hardware, CSB and SCK go through IO pads that have output-enable
control. When `spi_csb_en_o = 0`, the pad is in high-Z. If another device
were driving CSB (e.g., in a passthrough scenario), this would create
a bus conflict in real silicon.

In this simulation it is harmless because:
- spiflash is not a real pad — it's a behavioral model
- CSB is always driven by the SPI host (no other driver)

But it means the testbench does not accurately model pad-level behaviour.
If someone adds a second SPI master or a passthrough path, this gap
will cause incorrect simulation results.

**Recommendation:** Mirror the tristate logic used for io lines:
```sv
wire spi_csb = spi_csb_en_o ? spi_csb_o : 1'bz;
wire spi_sck = spi_sck_en_o ? spi_sck_o : 1'bz;
spiflash u_spiflash (.csb(spi_csb), .clk(spi_sck), ...);
```

**2. No simulation timeout assertion**

The testbench relies on `-c <cycles>` to stop runaway simulations.
There is no in-testbench timeout that prints a meaningful message
like "TIMEOUT after N cycles" and terminates cleanly. If the cycle
limit is hit mid-execution, the simulation just stops — the UART log
is incomplete and there is no clear failure indication.

**Recommendation:** Add an always block with a cycle counter that
calls `$fatal` with a timeout message after a safe upper bound.

**3. No pass/fail capture from the testbench side**

The testbench has no mechanism to parse `uart0.log` or monitor the
UART TX line for the "PASS"/"FAIL" string and set a simulation exit
code accordingly. CI/CD must parse the log file externally.

**Recommendation:** Add a DPI or string-match mechanism that monitors
UART output for known pass/fail strings and calls `$finish` with an
appropriate exit code.

**4. No assertion coverage**

There are zero SystemVerilog assertions (`assert`, `assume`, `cover`)
in the testbench. Basic bus protocol checks (TileLink-UL handshake
validity, SPI CS/SCK relationship) are not monitored.

**5. BAUD rate must be manually kept in sync with firmware**

```sv
uartdpi #(.BAUD(921_600), .FREQ(50_000_000)) ...
```
vs firmware:
```c
#define BAUD_RATE   (921600)
#define SYSCLK_FREQ (50000000)
```
These are not linked. If the firmware baud rate is changed, the testbench
must be manually updated and the simulator recompiled. A mismatch causes
all UART output to be garbled with no error message.

---

### Overall Assessment

The testbench is a **functional prototype** — it does enough to run the
simulation and produce observable output. The tristate wiring for the SPI
data lines is technically correct. For a production DV environment it would
need: in-testbench pass/fail detection, protocol assertions, timeout
handling, and proper output-enable gating for CSB/SCK.

---

## Part 3 — Role of `spiflash.v`

### What it is

`spiflash.v` is a **behavioral SPI NOR flash model** originally from the
PicoSoC/PicoRV32 project (Claire Wolf / YosysHQ, ISC license).
It emulates the external SPI flash chip that would sit outside the SoC
on a real PCB. It exists entirely in simulation — there is no RTL equivalent.

### Why it exists in this project

The SPI host IP is a bus-facing peripheral — it has a TileLink register
interface and SPI IO pads, but no flash memory. Something must play
the role of the flash device on the other end of those SPI wires.
`spiflash.v` fills that role in Verilator simulation.

### What it models

| Capability | Detail |
|-----------|--------|
| Flash size | 16 MB (128 Mbit) `reg [7:0] memory [0:16M-1]` |
| Memory init | `$readmemh(firmware_file, memory)` — loads a hex file |
| SPI modes | Single (standard), Dual (BB), Quad (EB), Quad DDR (ED) |
| Commands | 0xAB (power up), 0xB9 (power down), 0xFF (reset XIP), 0x03 (read), 0xBB (dual read), 0xEB (quad read), 0xED (quad DDR read) |
| Timing model | `#1` delays on IO outputs and sampled inputs |
| Auto-increment | `spi_addr` increments after each byte during burst reads |

### How the power-up guard works

```verilog
reg powered_up = 0;

// On receiving command byte:
if (spi_cmd == 8'h ab) powered_up = 1;   // 0xAB: release from deep power-down
if (spi_cmd == 8'h b9) powered_up = 0;   // 0xB9: enter deep power-down

// 0x03 READ only executes if powered_up:
if (powered_up && spi_cmd == 'h 03) begin
    // accumulate address bytes and load data
end
```

If firmware sends a READ command without first sending power-up (0xAB),
the model silently ignores the command — `buffer` is never loaded from
`memory`, MISO stays driven by the all-zero buffer. The firmware receives
all zeros, which is a silent data corruption rather than an error.

This models the behaviour of real SPI NOR flash that starts in deep
power-down mode. The firmware **must** send 0xAB before any reads.

### How reads work step by step

1. CS asserted (CSB=0): `always @(csb)` fires, state resets.
2. SCK rising edges: `mode_spi` — bits of MOSI shifted into `buffer`.
3. After 8 bits: `spi_action` called.
   - Byte 1: decode opcode (0x03), set `spi_cmd`.
   - Byte 2: `spi_addr[23:16] = buffer`
   - Byte 3: `spi_addr[15:8] = buffer`
   - Byte 4: `spi_addr[7:0] = buffer`; load `buffer = memory[spi_addr]`; `spi_addr++`
   - Byte N (N≥5): data bytes — `buffer = memory[spi_addr]`; `spi_addr++`
4. SCK falling edges: drive `io1 = buffer[7]` (MSB first on MISO).
5. CS deasserted (CSB=1): state resets.

### What it does NOT model

- Write operations (0x02 page program, 0x20 sector erase, etc.)
- Status register (0x05 RDSR) — no write-in-progress bit
- Realistic access time (tACC) — the `#1` delay is a token placeholder
- Quad-mode requires a mode register in real devices (not modelled)
- XIP (Execute in Place) mode beyond the basic `xip_cmd` mechanism
- Device ID registers (JEDEC ID, etc.)
- Write protection (WP pin)

### Relationship to the real PCB

On real hardware, `spiflash.v` is replaced by a physical device such as
a Winbond W25Q128 or Cypress S25FL064L soldered to the PCB.
The SPI signals (SCK, CSB, MOSI, MISO) route from the SoC's IO pads
to the flash device's pins. The firmware's register writes go through the
same SPI host IP registers, producing identical waveforms.

The only difference: real devices have finite access times, power-up
delay requirements, and temperature/voltage dependencies that the
behavioral model does not capture.
