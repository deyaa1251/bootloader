# Flash Simulation — Complete Implementation Walkthrough

This document explains every layer of the flash simulation, from silicon-level SPI protocol
up through the Verilator testbench, in the order data actually flows during a simulation run.

---

## 1. System Overview

```
┌─────────────────────────────────────────────────────────────────┐
│                      Verilator Simulation                       │
│                                                                 │
│  ┌──────────────┐  TileLink-UL   ┌──────────────────────────┐  │
│  │  ibex CPU    │◄──────────────►│  xbar_main (crossbar)    │  │
│  │  (RV32IMC)   │                │                          │  │
│  └──────────────┘                │  0x00100000 → SRAM       │  │
│         │                        │  0x40300000 → SPI Host   │  │
│    boot.S/link.ld                │  0x80000000 → UART       │  │
│    hello_world.c                 └───────┬──────────┬───────┘  │
│                                          │          │           │
│                                   ┌──────┴──┐  ┌───┴──────┐   │
│                                   │SPI Host │  │  UART    │   │
│                                   │(OT IP)  │  │  (OT IP) │   │
│                                   └──────┬──┘  └───┬──────┘   │
│                                    SCK/CSB/         │          │
│                                    SD[3:0]     uartdpi (DPI)   │
│                                          │          │          │
│                                   ┌──────┴──┐   uart0.log      │
│                                   │spiflash │                  │
│                                   │  .v     │                  │
│                                   └─────────┘                  │
└─────────────────────────────────────────────────────────────────┘
```

**Key components:**

| Component | File | Role |
|-----------|------|------|
| ibex CPU | vendored | Executes RISC-V firmware |
| xbar_main | rtl/autogen/xbar_main.sv | TileLink-UL address decoder/router |
| SPI Host | vendor/lowrisc_ip/ip/spi_host/ | OpenTitan SPI master peripheral |
| UART | vendor/lowrisc_ip/ip/uart/ | OpenTitan UART peripheral |
| spiflash | dv/spiflash.v | Behavioral SPI NOR flash model |
| uartdpi | vendored DV | DPI model, writes characters to uart0.log |
| top_verilator | dv/top_verilator.sv | Testbench top — wires everything together |
| hello_world.c | sw/hello_world.c | Firmware: init SPI, power-up flash, read 4 bytes |

---

## 2. Address Map

The crossbar (`xbar_main`) routes TileLink-UL transactions based on address.
These are the live values from `rtl/autogen/tl_main_pkg.sv`:

| Peripheral | Base Address | Size | Mask |
|------------|-------------|------|------|
| SRAM       | 0x00100000  | 128 KiB | 0x0001FFFF |
| SPI Host   | 0x40300000  | 4 KiB   | 0x00000FFF |
| UART       | 0x80000000  | 4 KiB   | 0x00000FFF |

The firmware `#defines` match these exactly:
```c
#define UART_BASE     (0x80000000)
#define SPI_HOST_BASE (0x40300000)
```

The ibex boot address is hardwired in `soc_mod.sv`:
```sv
.boot_addr_i (32'h00100000),
```
Ibex fetches its first instruction at `boot_addr + 0x80 = 0x00100080`,
which is where `boot.S` places the reset vector (`.org 0x80`).

---

## 3. Boot Sequence (`boot.S` + `link.ld`)

### Memory layout (from `link.ld`)

```
0x00100000  ┌──────────────────┐  ← RAM origin, _vectors_start
            │  .vectors        │  128 bytes (32 × jal x0, default_exc_handler)
0x00100080  │  reset vector    │  ← jal x0, reset_handler  (boot_addr + 0x80)
            │  .text           │
            │  .rodata         │
            │  .data           │
            │  .bss            │
0x0011F000  ├──────────────────┤
            │  stack (4 KiB)   │  grows downward from 0x00120000
0x00120000  └──────────────────┘
```

### Reset handler steps
1. Zeroes all 31 general-purpose registers (x1–x31).
2. Loads `_stack_start` (0x00120000) into x2 (sp).
3. Clears the entire `.bss` section (loop from `_bss_start` to `_bss_end`).
4. Calls `main(0, 0)`.
5. If `main` returns (it won't — it ends in `while(1){}`), executes `wfi` loop.

---

## 4. SPI Host Register Map (NumCS = 1)

The SPI host IP is parameterised with `NumCS = 1` (one chip-select line).
`CONFIGOPTS` is a multi-register with one entry per CS line.
With NumCS=1 it occupies exactly 4 bytes at offset 0x18, not 16 bytes.
All subsequent registers follow immediately after.

Offsets verified against `vendor/lowrisc_ip/ip/spi_host/rtl/spi_host_reg_pkg.sv`:

| Register       | Offset | Notes |
|----------------|--------|-------|
| INTR_STATE     | 0x00   | |
| INTR_ENABLE    | 0x04   | |
| INTR_TEST      | 0x08   | |
| ALERT_TEST     | 0x0C   | |
| CONTROL        | 0x10   | SPIEN(31), SW_RST(30), OUTPUT_EN(29), watermarks |
| STATUS         | 0x14   | READY(31), ACTIVE(30), TXFULL(29)…RXEMPTY(24), RXQD[15:8], TXQD[7:0] |
| CONFIGOPTS[0]  | 0x18   | Only index 0 valid when NumCS=1 |
| CSID           | 0x1C   | Active chip-select index |
| COMMAND        | 0x20   | DIRECTION[13:12], SPEED[11:10], CSAAT[9], LEN[8:0] |
| RXDATA         | 0x24   | Window — each 32-bit read pops 4 bytes from RX FIFO |
| TXDATA         | 0x28   | Window — each 32-bit write pushes 4 bytes to TX FIFO |
| ERROR_ENABLE   | 0x2C   | |
| ERROR_STATUS   | 0x30   | |
| EVENT_ENABLE   | 0x34   | |

### CONFIGOPTS field layout (offset 0x18)

| Bits    | Field    | Description |
|---------|----------|-------------|
| [15:0]  | CLKDIV   | SPI_CLK = SYSCLK / (2 × (CLKDIV+1)) |
| [19:16] | CSNIDLE  | CS idle time between transactions (in SPI clocks) |
| [23:20] | CSNTRAIL | CS hold time after last SCK edge |
| [27:24] | CSNLEAD  | CS setup time before first SCK edge |
| [29]    | FULLCYC  | Full-cycle sampling mode |
| [30]    | CPHA     | SPI clock phase |
| [31]    | CPOL     | SPI clock polarity |

### COMMAND field layout (offset 0x20)

| Bits    | Field     | Values |
|---------|-----------|--------|
| [8:0]   | LEN       | Number of bytes minus 1 (LEN=3 means 4 bytes) |
| [9]     | CSAAT     | 1 = keep CS asserted after this segment |
| [11:10] | SPEED     | 0=single, 1=dual, 2=quad |
| [13:12] | DIRECTION | 0=dummy, 1=RX, 2=TX, 3=bidir |

### STATUS field layout (offset 0x14)

| Bit | Field   | Meaning |
|-----|---------|---------|
| 31  | READY   | 1 = command queue has room for a new COMMAND write |
| 30  | ACTIVE  | 1 = SPI bus transaction in progress |
| 29  | TXFULL  | TX FIFO is full |
| 28  | TXEMPTY | TX FIFO is empty |
| 24  | RXEMPTY | RX FIFO is empty |
| [15:8] | RXQD | Number of 32-bit words in RX FIFO |
| [7:0]  | TXQD | Number of 32-bit words in TX FIFO |

---

## 5. TX/RX FIFO Word Packing (BYTEORDER=1)

This is the most subtle aspect of the SPI host and the source of one of the bugs.

The SPI host's TXDATA and RXDATA registers are **FIFO windows**.
Each 32-bit access moves one complete 4-byte word in or out of the FIFO.
There is no byte-granular access — every read/write operates on a full word.

With `BYTEORDER=1` (the compile-time IP parameter in this design):

**Transmit:** byte 0 (bits[7:0]) of the FIFO word is shifted out first.
```
TXDATA word:  [31:24]=B3  [23:16]=B2  [15:8]=B1  [7:0]=B0
Wire order:   B0 → B1 → B2 → B3   (B0 first on MOSI)
```

**Receive:** the first byte received from the flash goes into bits[7:0].
```
Wire order:   B0 → B1 → B2 → B3   (B0 first from MISO)
RXDATA word:  [31:24]=B3  [23:16]=B2  [15:8]=B1  [7:0]=B0
```

**Consequence:** to send N bytes, you must write ⌈N/4⌉ words to TXDATA,
and to read N bytes, you must do ⌈N/4⌉ reads from RXDATA.
Each read of RXDATA pops an entire word — 4 bytes disappear from the FIFO.

---

## 6. Firmware Execution Flow (`hello_world.c`)

### 6.1 UART Initialisation

```c
uint32_t nco = (uint32_t)(((uint64_t)BAUD_RATE << 20) / SYSCLK_FREQ);
DEV_WRITE(uart + UART_CTRL_REG, (nco << 16) | 0x3U);
```

The OpenTitan UART uses a fixed-point NCO for baud rate generation.
Formula: `NCO = (BAUD_RATE × 2²⁰) / SYSCLK_FREQ`
With 921600 baud and 50 MHz: NCO ≈ 19327 (0x4B5F).
Written to CTRL[31:16]. The `| 0x3U` sets CTRL[0]=TX_EN and CTRL[1]=RX_EN.

### 6.2 SPI Host Reset

```c
DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CONTROL, CONTROL_SW_RST);  // bit 30
DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CONTROL, 0);               // clear
spi_wait_ready();
```

SW_RST flushes both FIFOs and resets internal state machines.
After clearing it, `spi_wait_ready()` polls until READY=1 AND ACTIVE=0.
This guarantees the IP has fully come out of reset before any configuration.

### 6.3 CONFIGOPTS Setup

```c
uint32_t configopts = (SPI_CLKDIV   <<  0) |  // = 24 → 1 MHz SPI
                      (SPI_CSNLEAD  << 24) |  // = 0xF cycles
                      (SPI_CSNTRAIL << 20) |  // = 0xF cycles
                      (SPI_CSNIDLE  << 16);   // = 0xF cycles
```

`SPI_CLKDIV = (SYSCLK_FREQ / (2 × SPI_CLK_FREQ)) - 1 = (50M / 2M) - 1 = 24`

CPOL=0, CPHA=0 → SPI Mode 0: SCK idles low, data sampled on rising edge.
This matches the spiflash model's behaviour (samples MOSI on posedge clk).

### 6.4 Enable the SPI Host

```c
DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CSID, 0);        // use CS line 0
DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CONTROL,
          CONTROL_SPIEN | CONTROL_OUTPUT_EN);         // bits 31 and 29
spi_wait_ready();
```

`OUTPUT_EN` (bit 29) enables the IO pad drivers (SCK, CSB, SD[3:0]).
`SPIEN` (bit 31) enables the SPI host engine.
Without both set, no signals appear on the SPI bus.

### 6.5 Flash Power-Up (Command 0xAB)

The spiflash model starts with `powered_up = 0`.
Any read command (0x03) issued before power-up is silently ignored.
The power-up command (0xAB) sets `powered_up = 1`.

```c
spi_tx_byte(FLASH_CMD_PWRUP);   // writes 0x000000AB to TXDATA (1 FIFO word)
spi_cmd_tx(1, 0);               // TX 1 byte, CSAAT=0 (CS releases after)
```

`spi_cmd_tx(1, 0)` builds the COMMAND word:
- DIRECTION = TX (0x2 << 12)
- LEN = 0 (1 byte − 1)
- CSAAT = 0 (release CS after)
- SPEED = standard

The SPI host asserts CSB low, clocks out byte0 of the FIFO word (0xAB)
on MOSI, then deasserts CSB. One FIFO word is consumed.

The spiflash model responds by setting `powered_up = 1` when it
receives `bytecount==1` and `spi_cmd == 0xAB`.

### 6.6 Flash Read (Command 0x03)

**Step A — TX phase (opcode + address)**

```c
spi_tx_pack4(FLASH_CMD_READ, 0x00, 0x00, 0x00);
// Packs into word: 0x00_00_00_03
// With BYTEORDER=1: transmitted order → 0x03, 0x00, 0x00, 0x00
spi_cmd_tx(4, 1);   // TX 4 bytes, CSAAT=1 (keep CS asserted)
```

`spi_tx_pack4` writes exactly ONE word to TXDATA.
The COMMAND sends 4 bytes, consuming exactly ONE word from the FIFO.
No stale words remain after this transaction.

Inside `spiflash.v`, on each rising SCK edge (in `mode_spi`):
- bytecount=1: receives 0x03 → sets `spi_cmd = 0x03`
- bytecount=2: receives 0x00 → `spi_addr[23:16] = 0`
- bytecount=3: receives 0x00 → `spi_addr[15:8] = 0`
- bytecount=4: receives 0x00 → `spi_addr[7:0] = 0`; loads `memory[0]` into buffer

**Step B — RX phase (data)**

```c
spi_cmd_rx(4);   // RX 4 bytes, CSAAT=0 (CS releases after)
```

COMMAND: DIRECTION=RX, LEN=3, CSAAT=0.
CS remains asserted (from previous CSAAT=1 segment).
The SPI host clocks SCK 32 times while holding MOSI at 0.
On each falling SCK edge, `spiflash.v` drives bit 7 of its buffer
onto io1 (MISO), then shifts buffer left.
On each rising SCK edge, the SPI host samples io1.

As bytes complete inside the flash model:
- bytecount=5 (first RX byte): buffer = memory[0] = 0xDE → drives bits on io1
- bytecount=6: spi_addr increments, buffer = memory[1] = 0xAD
- bytecount=7: buffer = 0xBE
- bytecount=8: buffer = 0xEF

After 32 clock edges, the SPI host has 4 bytes packed into 1 RX FIFO word.
CS is then deasserted (CSAAT=0). `spi_wait_ready()` confirms ACTIVE=0.

**Step C — Error check**

```c
uint32_t errs = DEV_READ(SPI_HOST_BASE + SPI_HOST_ERROR_STATUS);
if (errs) { /* print and halt */ }
```

**Step D — Read RX FIFO**

```c
uint32_t rxword = spi_rx_word();
// rxword = 0xEFBEADDE  (BYTEORDER=1: first byte received → bits[7:0])
rd[0] = (rxword >>  0) & 0xFF;  // 0xDE — first byte received from flash
rd[1] = (rxword >>  8) & 0xFF;  // 0xAD
rd[2] = (rxword >> 16) & 0xFF;  // 0xBE
rd[3] = (rxword >> 24) & 0xFF;  // 0xEF
```

One call to `spi_rx_word()` pops the entire 4-byte word.
Calling it again would stall (RXEMPTY=1) — this is why the old
`spi_rx_byte()` loop was broken (see errors doc).

### 6.7 Pass/Fail

```
R=DEADBEEF
PASS
```

`rd[0..3]` == {0xDE, 0xAD, 0xBE, 0xEF} → pass condition true.
Output via UART to `uart0.log` through the uartdpi DPI model.

---

## 7. SPI Bus Signal Wiring (`top_verilator.sv`)

```
soc_mod (SPI Host)           spiflash.v
─────────────────            ──────────
spi_sck_o ──────────────────► clk
spi_csb_o ──────────────────► csb

spi_sd_en_o[0]─┐
spi_sd_o[0]  ──┤ tristate ──► io0 (MOSI)
               └ (Z if !en)

                              io1 (MISO) ──► spi_sd_i[1]

spi_sd_en_o[2]─┐
spi_sd_o[2]  ──┤ tristate ──► io2
               └

spi_sd_en_o[3]─┐
spi_sd_o[3]  ──┤ tristate ──► io3
               └

spi_sd_i = {spi_io3, spi_io2, spi_io1, spi_io0}
```

`io0` (MOSI) is driven by the SPI host when `spi_sd_en_o[0]=1`, else Z.
`io1` (MISO) is driven by `spiflash` via `io1_oe`/`io1_dout` internals.
The spiflash model uses `assign #1 io1 = io1_oe ? io1_dout : 1'bz` —
but with `--no-timing`, the #1 propagation delay is ignored.

---

## 8. spiflash.v Internal State Machine

The model maintains:
- `powered_up`: must be 1 (set by 0xAB) before reads work
- `mode`: current SPI mode (spi=1, dspi_rd=2, dspi_wr=3, qspi_rd=4, qspi_wr=5, ddr variants)
- `bytecount`: byte position within current CS assertion
- `spi_addr`: current 24-bit read address (auto-increments during burst reads)
- `memory[0:16M-1]`: 16 MB (128 Mbit) flash array loaded from hex file

On CSB rising edge: all state resets (buffer=0, bytecount=0, mode→spi).
On SCK rising edge (in spi mode): shift MOSI bit into buffer; on byte boundary call `spi_action`.
On SCK falling edge: drive MISO from buffer[7] (next bit to transmit).

`spi_action` is called after each complete byte:
- Decodes the command opcode (byte 1)
- Accumulates the address (bytes 2–4 for 0x03 READ)
- On byte ≥ 5 (data phase): loads `memory[spi_addr]` into buffer and increments spi_addr

---

## 9. Build System

```bash
# sw/build.sh
riscv32-unknown-elf-gcc -march=rv32imc -mabi=ilp32 -static -mcmodel=medany \
    -Wall -g -fvisibility=hidden -ffreestanding -c sw/hello_world.c

riscv32-unknown-elf-gcc -march=rv32imc -mabi=ilp32 -static -mcmodel=medany \
    -Wall -g -fvisibility=hidden -ffreestanding -c sw/boot.S

riscv32-unknown-elf-gcc -march=rv32imc -mabi=ilp32 -static -mcmodel=medany \
    -nostdlib -nostartfiles -Tsw/link.ld boot.o hello_world.o -o hello_world.elf
```

The `-march=rv32imc` matches the ibex configuration (`RV32M=RV32MFast`, no B extension, no F/D).
`-ffreestanding` disables standard library assumptions (no libc).
`-nostdlib -nostartfiles` prevents the toolchain from injecting its own crt0.

The simulator is pre-built at:
`build/marno_soc_main_0/sim-verilator/Vtop_verilator`

Run command:
```bash
./build/marno_soc_main_0/sim-verilator/Vtop_verilator \
    -E hello_world.elf \
    +firmware=sw/flash_test.hex \
    -c 5000000
```

- `-E hello_world.elf` loads firmware ELF into SRAM
- `+firmware=sw/flash_test.hex` passed to spiflash via `$value$plusargs`
- `-c 5000000` cycle limit (5M cycles)

Flash data file `sw/flash_test.hex`:
```
DE AD BE EF CA FE BA BE
```
The firmware reads the first 4 bytes (0xDEADBEEF) and checks for PASS.
