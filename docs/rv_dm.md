# RISC-V Debug Module (rv_dm)

## Overview

This SoC integrates the OpenTitan `rv_dm` debug module, which wraps the PULP `dm_top`
debug module and is fully compliant with the
[RISC-V Debug Specification version 0.13.2](https://github.com/riscv/riscv-debug-spec/raw/4e0bb0fc2d843473db2356623792c6b7603b94d4/riscv-debug-release.pdf).

The debug module allows an external debugger (GDB) to halt the CPU, inspect registers and
memory, set breakpoints, inject faults, and resume execution — all through a JTAG interface.
In simulation, the physical JTAG wires are replaced by a virtual TCP connection via the
`jtagdpi` bridge, making the full GDB debug flow available without any physical hardware.

---

## How to Debug (Quick Start)

The OpenTitan debug module is compliant with the RISC-V Debug Specification, which makes
the connection to OpenOCD and by consequence GDB seamless.

### Prerequisites

```bash
pip install -r python-requirements.txt
fusesoc --cores-root=. run --target=sim --tool=verilator --setup --build marno:soc:main
```

### Starting a Debug Session

A debug session requires three processes running simultaneously:

1. **Simulation** — runs the SoC and opens the virtual JTAG socket
2. **OpenOCD** — connects to the simulation via JTAG DPI and exposes a GDB server
3. **GDB** — connects to OpenOCD and provides the debug interface

A `debug.sh` script automates all three. It compiles a debug build, starts the simulation,
waits for the JTAG socket, starts OpenOCD, waits for the GDB port, then opens a tmux session
with three panes — simulation log, OpenOCD log, and GDB.

```bash
bash sw/debug/debug.sh simulate_flash.elf
```

This produces three tmux panes:

- **Top left** — `tail -f sim.log` (simulation output)
- **Top right** — `tail -f openocd.log` (OpenOCD output)
- **Bottom** — GDB interactive session

### Resetting and Rerunning

The debug module supports `monitor reset` which triggers an `ndmreset` — a non-debug-module
reset that restarts the CPU while keeping the JTAG connection and debug session alive.

!!! warning
    `ndmreset` does **not** clear SRAM. If you reset and rerun, the previous run's data
    remains in SRAM. The correct workflow when you need a clean state is to exit the
    debugger and rerun `debug.sh`.

After a `monitor reset`, always run:
```
monitor reset
monitor sleep 200
monitor halt
set _debug_wait = 0
```

---

## Supported GDB Commands

All examples use `simulate_flash.c`. The CPU must be released from the `_debug_wait` spin
loop first with `set _debug_wait = 0` before the application code runs.

### Breakpoints

The most useful breakpoint in `simulate_flash.c` is at the CRC verification check — the
last security gate before the application jumps:

```gdb
set _debug_wait = 0
break simulate_flash.c:316
continue
print/x computed_crc
print/x stored_crc
```

This halts just before the CRC comparison, letting you inspect both values. In a real
scenario this is where you would catch a corrupted image before it boots.

Up to **4 hardware breakpoints** are available simultaneously (`DbgHwBreakNum = 4`).
When all four are occupied, GDB automatically falls back to software breakpoints which
patch an `ebreak` instruction into SRAM at the target address.

### Stepping

The copy loop at line 301 is the best stepping example — it shows the difference between
`step` and `next`:

```gdb
set _debug_wait = 0
break simulate_flash.c:301
continue
next    # advances one loop iteration, stays at loop level
step    # enters flash_read_word() and shows the full SPI transaction
finish  # runs to end of flash_read_word, returns to the loop
```

- `next` — executes the current line including any function calls without entering them
- `step` — enters the function call and stops at its first line
- `finish` — runs to the end of the current function and returns to the caller

### Inspection

After the copy loop completes, inspect what was loaded into SRAM:

```gdb
break simulate_flash.c:306
continue
print/x magic
print/x size
print/x stored_crc
print/x computed_crc
x/4xw 0x00110000
```

- `print/x <var>` — reads a variable by name using DWARF debug symbols (requires `-g` flag)
- `x/Nxw <addr>` — reads raw memory at a physical address (works without symbols)
- `info registers` — dumps all CPU registers

`x/4xw 0x00110000` shows the first 4 words of the image copied into SRAM — a direct
verification that the copy loop worked correctly.

### Memory

Read and write memory directly by address:

```gdb
x/4xw 0x00110000        # read 4 words from APP_BASE
x/1xw 0x40300014        # read SPI STATUS register directly
set {uint32_t}0x00110000 = 0xDEADBEEF   # corrupt first word in SRAM
```

Memory reads use the **System Bus Access** interface — the DM reads the address directly
over the TL-UL bus without involving the CPU. The CPU remains halted throughout.

### Fault Injection

GDB can deliberately corrupt state to verify that error handling works correctly. Each
`ERR:` message in `simulate_flash.c` is a safety net — fault injection proves each one fires:

**Corrupt the magic number:**
```gdb
set _debug_wait = 0
break simulate_flash.c:279
continue
set magic = 0xDEADBEEF
continue
# Expected: ERR: BAD MAGIC printed to uart0.log
```

**Corrupt the size:**
```gdb
set size = 0xFFFFFFFF
continue
# Expected: ERR: BAD SIZE
```

**Corrupt the image in SRAM after copy:**
```gdb
break simulate_flash.c:306
continue
set {uint32_t}0x00110000 = 0x00000000
continue
# Expected: ERR: BAD CRC
```

---

## Unsupported GDB Commands

### Watchpoints

Hardware watchpoints are not supported. When you attempt:

```gdb
watch dst[i]
```

GDB fails silently or reports an error. The root cause is in
`vendor/lowrisc_ibex/rtl/ibex_cs_registers.sv`:

```systemverilog
assign tmatch_control_d = csr_wdata_int[2];  // only execute bit captured
```

```systemverilog
selected_tmatch_control, // execute : supported
1'b0,                    // store   : hardwired zero
1'b0                     // load    : hardwired zero
```

Ibex implements trigger type 2 (`mcontrol`) from the RISC-V debug spec but only the
`execute` bit. The `store` and `load` bits are hardwired to `1'b0` — not a configuration
choice, not a software limitation. The comparator circuit for data address matching does
not exist in the silicon.

**Workaround:** set a breakpoint on the line after the assignment and `print` the value.

### Halt-on-reset

```gdb
monitor reset halt
```

This does not work. The PULP `dm_top` has `hasresethaltreq = 1'b0` — it cannot request
that the CPU halts immediately at reset before executing any instructions.

**Workaround:** the `_debug_wait` spin loop. See the Decisions section.

---

## Connection Architecture

### How the Chain Works

The diagram below shows the full connection from GDB down to the RISC-V hart:

![Debug Connection Architecture](images/VTX-system(2).png)

The chain has five layers:

```
GDB  ──(RSP / TCP :3333)──►  OpenOCD  ──(remote_bitbang / TCP :44853)──►  jtagdpi
                                                                               │
                                                              TCK, TMS, TDI, TDO
                                                                               │
                                                                           rv_dm
                                                                          DTM → DM
                                                                               │
                                                                    debug_req / progbuf
                                                                               │
                                                                           Ibex CPU
```

### JTAG DPI — The Virtual Connection

In simulation there are no physical JTAG wires. The `jtagdpi` module replaces the entire
physical layer — the JTAG dongle, the PCB traces, and the chip pins — with a TCP socket.

As shown in the diagram, `jtagdpi` sits between OpenOCD and the JTAG DTM and acts as a
**bridge**: on one side it speaks the `remote_bitbang` ASCII protocol over TCP, on the
other side it drives real RTL wire signals into `rv_dm`.

The bridge is implemented in two parts:

**`dv/jtagdpi/jtagdpi.c`** — C code that runs inside Verilator:

- At startup: opens a TCP server socket on port 44853 and waits for OpenOCD to connect
- Every clock cycle: reads one ASCII byte from the TCP socket, decodes it into
  `TCK`, `TMS`, `TDI` signal values, and if a read (`'R'`) is requested, sends the
  current `TDO` value back

**`dv/jtagdpi/jtagdpi.sv`** — SystemVerilog wrapper:

```systemverilog
always_ff @(posedge clk_i) begin
  if (active)
    jtagdpi_tick(ctx, jtag_tck, jtag_tms, jtag_tdi, jtag_trst_n, jtag_srst_n, jtag_tdo);
end
```

The `DPI-C` mechanism allows Verilator to call the C function every clock edge. The RTL
signals `jtag_tck`, `jtag_tms`, `jtag_tdi` are driven by the C function as if they were
real wire toggles. `rv_dm` never knows it is connected to software instead of silicon.

The `remote_bitbang` encoding is simple: each ASCII character `'0'`–`'7'` encodes three
bits `[TCK|TMS|TDI]`. The character `'R'` requests a TDO read. OpenOCD sends one character
per JTAG clock half-cycle.

On real hardware, `jtagdpi` is removed entirely and replaced by a physical JTAG dongle
(J-Link, FTDI) connected over USB. OpenOCD configuration is identical — only the
`adapter driver` line in `openocd.cfg` changes.

### OpenOCD

OpenOCD translates high-level GDB commands into JTAG bit sequences. A single GDB command
such as `break simulate_flash.c:316` results in OpenOCD executing a multi-step sequence:

1. Halt the CPU — DMI write to `dmcontrol.haltreq`
2. Poll until halted — DMI read of `dmstatus.allhalted`
3. Write breakpoint address — abstract command writing CSR `TDATA2`
4. Enable execute trigger — abstract command writing CSR `TDATA1`
5. Resume CPU — DMI write to `dmcontrol.resumereq`

Each DMI transaction is a 41-bit JTAG shift operation `{addr[6:0], data[31:0], op[1:0]}`.
Each bit becomes one ASCII character sent over TCP to jtagdpi.

OpenOCD is configured via `openocd.cfg`:

```
adapter driver remote_bitbang
remote_bitbang host localhost
remote_bitbang port 44853
jtag newtap riscv cpu -irlen 5
target create riscv.cpu riscv -chain-position riscv.cpu
riscv set_prefer_sba on
```

`riscv set_prefer_sba on` instructs OpenOCD to use the System Bus Access interface for
memory reads — the DM reads memory directly without involving the CPU.

### GDB

GDB connects to OpenOCD on port `:3333` using the GDB Remote Serial Protocol (RSP). GDB
never communicates with the hardware directly — it only speaks to OpenOCD.

When a debug ELF is loaded, GDB reads the DWARF debug sections (`.debug_line`,
`.debug_info`) embedded by the `-g` compiler flag. This allows GDB to resolve source file
line numbers to instruction addresses before sending any commands to OpenOCD.

---

## RTL Integration

### What Was Added

The following changes were made to integrate `rv_dm` into the SoC:

**`rtl/soc_mod.sv`** — instantiates `rv_dm` with:
```systemverilog
.DbgHwBreakNum(4)   // 4 hardware breakpoints
.DbgTriggerEn(1)    // trigger module enabled
```

The JTAG signals are exposed as top-level ports and connected to `jtagdpi` in the
simulation testbench `dv/top_verilator.sv`.

`rv_dm` is connected to the TL-UL crossbar through three interfaces:
- `regs_tl_d` — rv_dm's own configuration registers
- `mem_tl_d` — debug memory (program buffer, abstract data)
- `sba_tl_h` — system bus access host port

**`dv/top_verilator.sv`** — instantiates `jtagdpi` and connects its output signals to
the JTAG input ports of `rv_dm`.

### Reset Domains

`rv_dm` uses two reset signals:

- `rst_ni` — connected to the power-on reset. This is the reset that rv_dm itself uses.
- `rst_lc_ni` — connected to the system reset. Used only for NDM reset tracking — rv_dm
  monitors this signal to detect when an ndmreset it requested has completed.

This split ensures that when `ndmreset` fires and resets the rest of the system, rv_dm
itself stays alive and the JTAG connection is preserved.

### fetch_enable

Ibex has a `fetch_enable_i` port that gates instruction fetching. In this SoC it is
driven directly from `rv_dm`'s `debug_req_o` is not used for fetch gating — fetch_enable
is tied high. This means Ibex begins fetching immediately from the reset vector on every
reset, which is why halt-on-reset is not supported and the `_debug_wait` spin loop is
required instead.

---

## Known Limitations and Decisions

### The `_debug_wait` Spin Loop

The PULP `dm_top` does not support halt-on-reset (`hasresethaltreq = 1'b0`). After any
reset, the CPU starts executing immediately before the debug module can halt it. Without a
mechanism to pause at the entry point, there is no reliable way to set breakpoints before
the application runs.

The solution is a software spin loop at the start of `main()`:

```c
#ifdef DEBUG
volatile int _debug_wait = 1;
#endif

int main() {
#ifdef DEBUG
    while (_debug_wait) {}
#endif
    // application code
}
```

The CPU spins here after reset. GDB connects, sets breakpoints, then releases the CPU:

```gdb
set _debug_wait = 0
```

The loop is compiled only when the `-DDEBUG` flag is passed. Production builds compiled
without this flag contain no spin loop and are unaffected.

### Hardware Watchpoints Not Supported

Ibex's trigger CSR only implements execute-type triggers. The `store` and `load` bits in
`TDATA1` are hardwired to `1'b0` in `ibex_cs_registers.sv`. No data address comparator
exists in the RTL. Watchpoints cannot be supported without modifying Ibex's RTL.

### SRAM Preserved Across ndmreset

`monitor reset` triggers an ndmreset which resets the CPU but not SRAM. The previous
run's data remains in memory. This can cause unexpected behavior if the application
depends on SRAM being zero-initialized. Always restart the simulation for a clean state.

---

## Testing

To verify the debug connection is working:

```bash
bash sw/debug/debug.sh simulate_flash.elf
```

In the GDB pane:
```gdb
set _debug_wait = 0
break simulate_flash.c:320
continue
print/x computed_crc
print/x stored_crc
```

Expected: GDB halts at line 320 and prints matching CRC values. `uart0.log` should show
`MAGIC OK`, `SIZE OK`, `CRC OK`, and `This is a valid image` after releasing the CPU.
