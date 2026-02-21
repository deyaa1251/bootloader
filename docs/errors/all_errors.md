# All Errors — Complete Debug History

Every error encountered during this session, in the order they were discovered,
with root cause, observable symptom, and fix applied.

---

## Error 1 — Illegal Instruction at Boot

### Symptom
```
822000: Illegal instruction (hart 0) at PC 0x00100000
```
Ibex repeatedly faulted on the first instruction and looped forever through
the default exception handler (`default_exc_handler: j default_exc_handler`).

### Root Cause
The ELF was not being loaded into SRAM before simulation started.
The SRAM contained all-zeros (`0x00000000`), which is an illegal instruction
in the RV32IMC ISA. The `-E hello_world.elf` flag was missing from the run command.

### Fix
Always pass `-E hello_world.elf` to `Vtop_verilator`:
```bash
./build/.../Vtop_verilator -E hello_world.elf +firmware=sw/flash_test.hex -c 5000000
```

---

## Error 2 — Verilator Refused to Compile: `--timing` Required

### Symptom
```
%Error-NEEDTIMINGOPT: dv/spiflash.v:89:9:
  Use --timing or --no-timing to specify timing resolution
```

### Root Cause
`spiflash.v` uses Verilog delay syntax (`#1`) for propagation modelling:
```verilog
assign #1 io1 = io1_oe ? io1_dout : 1'bz;
assign #1 io0_delayed = io0;
```
Verilator requires an explicit decision: simulate the delays (`--timing`) or
ignore them (`--no-timing`). Without either flag, Verilator refuses to compile.

### Fix
Added `--no-timing` to `soc.core` Verilator options.
Rationale: the `#1` delays are 1 ns setup/hold margin guards for the
spiflash model's internal sampling logic. In a functional Verilator
simulation the exact timing is not modelled anyway, so ignoring them
is acceptable. The tradeoff: SPI timing margins are not exercised.
```yaml
verilator_options:
  - "--no-timing"
```

---

## Error 3 — Verilator Warning: TIMESCALEMOD

### Symptom
```
%Warning-TIMESCALEMOD: spiflash.v:21: Timescale of module spiflash
  does not agree with timescale of other modules
```

### Root Cause
`spiflash.v` declares `` `timescale 1 ns / 1 ps `` at the top.
The OpenTitan RTL modules do not use `timescale` directives.
Verilator warns when module timescales are inconsistent.

### Fix
Added `-Wno-TIMESCALEMOD` to `soc.core` Verilator options.
The warning is benign given `--no-timing` is already in effect.

---

## Error 4 — Verilator Warning: CASEINCOMPLETE

### Symptom
```
%Warning-CASEINCOMPLETE: spiflash.v:298: Incomplete case item
```

### Root Cause
`spiflash.v` uses a 4-bit `mode` register but the `case (mode)` statement
inside the `always @(csb, clk)` block does not cover all 16 possible
4-bit values — only the seven named mode constants (1–7).
Verilator warns about the uncovered states.

### Fix
Added `-Wno-CASEINCOMPLETE` to `soc.core` Verilator options.
The uncovered states (0 and 8–15) are never reached in normal operation.
This is a limitation of the spiflash behavioral model, not the RTL under test.

---

## Error 5 — Wrong STATUS Register Bit Positions

### Symptom
`spi_wait_ready()` either returned immediately without waiting or never returned.
The SPI host appeared to do nothing when commands were issued.

### Root Cause
The original firmware defined STATUS bits at the wrong positions:
```c
// WRONG — original code:
#define STATUS_READY   (1u << 0)   // should be bit 31
#define STATUS_RXEMPTY (1u << 7)   // should be bit 24
```

From `spi_host.hjson` (authoritative source):
```
STATUS[31] = READY
STATUS[30] = ACTIVE
STATUS[24] = RXEMPTY
```
The firmware was checking garbage bits and either always seeing "ready"
or never seeing it, depending on the actual STATUS register content.

### Fix
Corrected all STATUS bit definitions to match `spi_host.hjson`:
```c
#define STATUS_READY    (1u << 31)
#define STATUS_ACTIVE   (1u << 30)
#define STATUS_TXFULL   (1u << 29)
#define STATUS_TXEMPTY  (1u << 28)
#define STATUS_RXFULL   (1u << 25)
#define STATUS_RXEMPTY  (1u << 24)
```

---

## Error 6 — Wrong COMMAND Register Bit Positions

### Symptom
SPI commands were issued but no SPI transactions occurred. CSB never went low.

### Root Cause
The COMMAND register fields were encoded at the wrong bit positions.
Original (wrong) code placed DIRECTION at bits [1:0] and LEN without shift.
From `spi_host.hjson`:
```
COMMAND[13:12] = DIRECTION  (0=dummy, 1=RX, 2=TX, 3=bidir)
COMMAND[11:10] = SPEED      (0=single, 1=dual, 2=quad)
COMMAND[9]     = CSAAT
COMMAND[8:0]   = LEN        (number of bytes minus 1)
```

### Fix
Corrected COMMAND field definitions and the command-building code:
```c
#define COMMAND_DIRECTION_SHIFT (12)
#define COMMAND_LEN_SHIFT       (0)
#define COMMAND_SPEED_SHIFT     (10)
#define COMMAND_CSAAT           (1 << 9)

uint32_t cmd = (COMMAND_DIRECTION_TX  << COMMAND_DIRECTION_SHIFT) |
               (((len - 1) & 0x1FF)   << COMMAND_LEN_SHIFT)      |
               (COMMAND_SPEED_STANDARD << COMMAND_SPEED_SHIFT)    |
               (csaat ? COMMAND_CSAAT : 0);
```

---

## Error 7 — spi_wait_ready() Did Not Wait for Transaction Completion

### Symptom
Firmware issued an RX command, `spi_wait_ready()` returned, but RXDATA
was empty. The RX FIFO contained no data.

### Root Cause
The original `spi_wait_ready()` only checked `STATUS_READY`:
```c
while (!(s & STATUS_READY));  // WRONG — not sufficient
```
`READY=1` means the command queue has room for another command entry.
It does NOT mean the current transaction has completed.
`ACTIVE=1` while an SPI bus transaction is in progress.
The firmware was reading RXDATA before the bus transaction finished.

### Fix
Wait for both READY=1 AND ACTIVE=0:
```c
do {
    s = DEV_READ(SPI_HOST_BASE + SPI_HOST_STATUS);
} while (!(s & STATUS_READY) || (s & STATUS_ACTIVE));
```

---

## Error 8 — Wrong SPI Host Register Offsets (NumCS Assumption)

**This was the primary root cause of the simulation being stuck.**

### Symptom
With debug prints added, STATUS showed:
```
S0=81500001   (after SPIEN)
S1=81500001   (after power-up TX write to TXDATA)
S2=815000018  (TXQD never changed after 4 TXDATA writes!)
```
TXQD stayed constant, proving the TXDATA writes were going to the wrong address.
CSB never went low — no SPI transactions ever occurred.

### Root Cause
The firmware assumed `NumCS = 4`, which would give 4 CONFIGOPTS registers
occupying 16 bytes (0x18, 0x1C, 0x20, 0x24). All subsequent register
offsets were derived from this wrong assumption.

Actual hardware has `NumCS = 1`: CONFIGOPTS is a single 4-byte register at 0x18.

| Register | Firmware (wrong) | Actual (NumCS=1) | Error |
|----------|-----------------|-------------------|-------|
| CSID     | 0x28            | 0x1C              | +12 bytes |
| COMMAND  | 0x2C            | 0x20              | +12 bytes |
| RXDATA   | 0x30            | 0x24              | +12 bytes |
| TXDATA   | 0x34            | 0x28              | +12 bytes |
| ERROR_ENABLE  | 0x38       | 0x2C              | +12 bytes |
| ERROR_STATUS  | 0x3C       | 0x30              | +12 bytes |
| EVENT_ENABLE  | 0x40       | 0x34              | +12 bytes |

Effect:
- TXDATA writes (at 0x34) were hitting EVENT_ENABLE — silently ignored.
- COMMAND writes (at 0x2C) were hitting ERROR_ENABLE — no transactions triggered.
- The SPI bus was completely dead.

### Discovery Method
1. Added STATUS debug prints (S0=, S1=, S2=) via UART.
2. Observed TXQD=1 after 4 TXDATA writes (should have been 4) — confirmed writes going to wrong address.
3. Cross-referenced `vendor/lowrisc_ip/ip/spi_host/rtl/spi_host_reg_pkg.sv` — found actual offsets.
4. Confirmed against official docs: https://opentitan.org/book/hw/ip/spi_host/doc/registers.html

### Fix
Corrected all offsets to match `spi_host_reg_pkg.sv` (NumCS=1):
```c
#define SPI_HOST_CONFIGOPTS(n)  (0x18 + ((n) * 4))  // only index 0 valid
#define SPI_HOST_CSID           (0x1C)
#define SPI_HOST_COMMAND        (0x20)
#define SPI_HOST_RXDATA         (0x24)
#define SPI_HOST_TXDATA         (0x28)
#define SPI_HOST_ERROR_ENABLE   (0x2C)
#define SPI_HOST_ERROR_STATUS   (0x30)
#define SPI_HOST_EVENT_ENABLE   (0x34)
```

---

## Error 9 — UART_STATUS_TX_FULL Checked Wrong Bit

### Symptom
Silent — simulation still passed because neither TXFULL nor RXFULL was
ever asserted in simulation (uartdpi drains TX instantly).

### Root Cause
```c
#define UART_STATUS_TX_FULL (2)   // BUG: decimal 2 = 0x2 = bit 1 = RXFULL
```
OpenTitan UART STATUS register (offset 0x14):
- Bit 0 = TXFULL
- Bit 1 = RXFULL
- Bit 2 = TXEMPTY

The firmware was polling RXFULL (bit 1) instead of TXFULL (bit 0).
On real hardware under TX load, TXFULL would assert but the check would
miss it — characters would be written to a full FIFO and silently dropped.

### Fix
```c
#define UART_STATUS_TX_FULL (1)   // bit 0: TXFULL
```

---

## Error 10 — TX FIFO Pollution from Multi-Byte Writes

### Symptom
Simulation passed on the first run only. In a real multi-transaction scenario,
subsequent SPI TX transactions would transmit garbage data from stale FIFO words.

### Root Cause
The original read command loaded the TX FIFO incorrectly:
```c
spi_tx_byte(FLASH_CMD_READ);  // word 0: 0x00000003
spi_tx_byte(0x00);             // word 1: 0x00000000
spi_tx_byte(0x00);             // word 2: 0x00000000
spi_tx_byte(0x00);             // word 3: 0x00000000
spi_cmd_tx(4, 1);              // consumes only word 0 (4 bytes packed)
```
Each `spi_tx_byte()` pushed one 32-bit word to the FIFO.
The TX command for 4 bytes consumed only 1 word (4 bytes from word 0).
Words 1, 2, 3 (all 0x00000000) remained in the FIFO after the transaction.

Confirmed via STATUS debug: TXQD went from 4 → 3 (not 4 → 0) after `spi_cmd_tx(4, 1)`.

### Fix
Pack all 4 bytes into a single TXDATA write:
```c
spi_tx_pack4(FLASH_CMD_READ, 0x00, 0x00, 0x00);  // 1 word written
spi_cmd_tx(4, 1);                                  // 1 word consumed → TXQD: 1 → 0
```
`spi_tx_pack4` packs bytes into one word: `b0 | (b1<<8) | (b2<<16) | (b3<<24)`.

---

## Error 11 — spi_rx_byte() Called 4 Times for 4 Bytes (FIFO Pop Bug)

**This was the final bug — caused the simulation to stall in `spi_rx_byte()`.**

### Symptom
With all previous fixes applied, UART output was:
```
AR=T81500004BU81500003C
```
- `A`: power-up completed
- `T...B`: TX command completed
- `U...C`: RX command completed — data was received

But after `C`, simulation stalled. The second call to `spi_rx_byte()` hung
forever waiting for `STATUS_RXEMPTY` to clear.

### Root Cause
```c
// OLD — WRONG:
rd[0] = spi_rx_byte();  // DEV_READ(RXDATA) → pops 4-byte word, returns byte 0
rd[1] = spi_rx_byte();  // STALLS — RXEMPTY=1, FIFO is now empty
rd[2] = spi_rx_byte();
rd[3] = spi_rx_byte();
```
`RXDATA` is a FIFO window. Each 32-bit read pops one complete 4-byte word.
After receiving 4 bytes (1 FIFO word), the first `DEV_READ(RXDATA)` popped
all 4 bytes. The second call found an empty FIFO and stalled indefinitely.

### Fix
Read one 32-bit word and extract individual bytes from it:
```c
// CORRECT:
uint32_t rxword = spi_rx_word();   // one pop — all 4 bytes
rd[0] = (rxword >>  0) & 0xFF;    // first byte received (BYTEORDER=1 → LSB)
rd[1] = (rxword >>  8) & 0xFF;
rd[2] = (rxword >> 16) & 0xFF;
rd[3] = (rxword >> 24) & 0xFF;
```

---

## Error 12 — SW_RST Used Blind Cycle-Count Delay

### Symptom
Not a simulation failure but a correctness issue. A `for (volatile int i = 0; i < 100; i++);`
loop was used after SW_RST as a "wait long enough" workaround.

### Root Cause
The developer did not know how to confirm the IP had exited reset.
The loop iteration count (100) was arbitrary and not spec-driven.
At different CPU frequencies or compiler optimisation levels, this delay
would produce a different wall-clock time and might not be sufficient.

### Fix
Replace the blind delay with a `spi_wait_ready()` poll after clearing SW_RST:
```c
DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CONTROL, CONTROL_SW_RST);
DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CONTROL, 0);
spi_wait_ready();   // deterministic: waits for READY=1 AND ACTIVE=0
```

---

## Summary Table

| # | Error | Layer | Impact | Fixed |
|---|-------|-------|--------|-------|
| 1 | ELF not loaded (-E flag missing) | Simulation invocation | Fatal — CPU executes zeros | Yes |
| 2 | Verilator needs --timing decision | Build/Verilator | Build failure | Yes |
| 3 | TIMESCALEMOD warning | Build/Verilator | Warning only | Yes |
| 4 | CASEINCOMPLETE warning | Build/Verilator | Warning only | Yes |
| 5 | Wrong STATUS bit positions | Firmware | SPI never worked | Yes |
| 6 | Wrong COMMAND bit positions | Firmware | No SPI transactions | Yes |
| 7 | spi_wait_ready() checked READY only | Firmware | RXDATA read too early | Yes |
| 8 | NumCS=4 assumed → wrong register offsets | Firmware | Primary bug — SPI dead | Yes |
| 9 | UART_STATUS_TX_FULL wrong bit (bit 1 vs bit 0) | Firmware | Silent in sim, fatal in HW | Yes |
| 10 | TX FIFO pollution (4 words written, 1 consumed) | Firmware | Multi-transaction corruption | Yes |
| 11 | spi_rx_byte() called 4× for 1 FIFO word | Firmware | Infinite stall in RX loop | Yes |
| 12 | SW_RST delay was cycle-count loop | Firmware | Not spec-driven, fragile | Yes |
