# SPI Host

## What It Does

The SPI Host is driven by the Ibex LSU to read a signed application image from external
SPI NOR flash over a 4-wire QSPI bus and copy it into SRAM so the CPU can boot into it.
Only the LSU can reach the SPI Host — the instruction bus has no connection to it and
never needs one, since peripherals are data, not code.

The SPI Host lives at `0x40300000`. The external flash is the only device on the bus
(CSID=0 always). Reference: `vendor/lowrisc_ip/ip/spi_host/rtl/spi_host_reg_pkg.sv`.

---

## Initialization

The driver calls three functions in a fixed order: reset → configure → enable.
Order matters — writing CONFIGOPTS after SPIEN=1 has no effect until the next
transaction.

**Reset** clears the TX and RX FIFOs and returns the SPI Host to a known state.
We write SW_RST=1 then SW_RST=0, then poll STATUS until READY=1 and ACTIVE=0.
A blind delay loop is not sufficient — you must poll.

**Configure** sets the clock divider and chip-select timing margins in one write to
CONFIGOPTS. We run the SPI bus at 1 MHz from a 50 MHz system clock, giving CLKDIV=24
from the formula `CLKDIV = (50_000_000 / (2 × 1_000_000)) − 1`. The factor of 2 is
because the divider counts both clock edges — high half and low half — not full cycles.

All three CS timing fields (CSNLEAD, CSNTRAIL, CSNIDLE) are set to 0xF (15 SPI clock
cycles). These were not derived from a flash datasheet — the behavioral simulation model
has no timing requirements. On real hardware these must come from the flash datasheet
parameters tCSS, tCSH, and tRES respectively. Setting them to maximum is safe and conservative.

**Enable** sets SPIEN=1 and OUTPUT_EN=1. OUTPUT_EN gates the physical output buffers on
SCK, CSB, and all SD lines. It exists so multiple SPI controllers can share a bus without
driving each other — in our SoC there is only one controller, so it is always 1.

---

## Reading from Flash — the 0xEB Command

We use the Quad I/O Fast Read command (0xEB) for all flash reads. This is the only
command the bootloader issues after the initial power-up wake (0xAB).

The transaction has five phases:

```
Phase         Lines       Direction      Length
──────────────────────────────────────────────────────
Command 0xEB  io0 only    host → flash   1 byte   (single SPI)
Address        io0–io3    host → flash   3 bytes  (QSPI)
Mode byte      io0–io3    host → flash   1 byte   (QSPI, value 0x00)
Dummy clocks   —          —              8 SPI clocks
Data           io0–io3    flash → host   4 bytes  (QSPI)
```

The dummy count of 8 matches the `latency` parameter in the behavioral spiflash.v model.
This is in SPI clock cycles, not bytes. The COMMAND segment for the dummy phase sends
8 bytes at quad speed — 8 bytes × 4 bits/clock = not how to think about it. Think of it
as: the model counts 8 posedge SCK events during dummy, so the host must produce exactly
8 SPI clocks of dummy with direction=0.

**The address is sent in big-endian byte order over the QSPI lines.** The driver packs
the 24-bit flash address manually before writing to TXDATA:

```c
uint32_t packed = ((addr >> 16) & 0xFF)       |
                  (((addr >> 8) & 0xFF) << 8)  |
                  ((addr & 0xFF) << 16)         |
                  (0x00 << 24);   // mode byte
```

---

## Image Format and Safe Copy

The flash image is not a raw binary. It has a 12-byte header prepended by `mkflash.py`:

```
Offset  Size  Field
──────────────────────────────────────
0x00    4     Magic number: 0xB007C0DE (little-endian)
0x04    4     Application size in bytes (little-endian)
0x08    4     CRC32 of the application (IEEE 802.3, little-endian)
0x0C    N     Raw application binary
```

The bootloader reads and validates in strict order:

1. Read magic — must be exactly `0xB007C0DE`. Anything else halts immediately.
2. Read size — must be non-zero, a multiple of 4, and ≤ 64 KB. Anything else halts.
3. Read stored CRC from the header.
4. Copy the application word by word from flash into SRAM at `APP_BASE = 0x00110000`.
5. Compute CRC32 over the copied SRAM contents.
6. Compare computed CRC against stored CRC. Mismatch halts immediately.
7. Disable the SPI Host, then jump to APP_BASE.

The CRC is computed over the **SRAM copy**, not the flash directly. This means the CRC
check verifies the copy, not just the flash contents. A bit flip during the QSPI transfer
is caught here. A bad flash image that never loaded correctly is caught by the magic check.

The flash image is built with:
```bash
bash sw/image/build.sh
```
This compiles `uart.c`, links it at `0x00110000`, extracts the raw binary, and runs
`mkflash.py` to prepend the header. The output is `firmware.hex` — one byte per line
in hex, loaded into the behavioral flash model via `$readmemh`.

---

## Verification

```bash
# Build the flash image
bash sw/image/build.sh

# Build the bootloader ELF
bash sw/build.sh

# Rebuild the Verilator simulation (only needed after RTL changes)
fusesoc --cores-root=. run --target=sim marno:soc:main

# Run
./build/marno_soc_main_0/sim-verilator/Vtop_verilator \
    -E hello_world.elf -c 2000000

# Check
cat uart0.log
```

Expected output:
```
MAGIC OK
SIZE OK
CRC OK
This is a valid image
```

Any deviation from this sequence identifies exactly which check failed and at what stage.

---

## Gotchas

These are not in any datasheet. They cost real debugging time.

| Symptom | Root Cause | Fix |
|---|---|---|
| SPI completely dead, CSB never asserts | NumCS=1 in this vendored commit — all register offsets shifted by 12 bytes because NumCS=4 was assumed | Always read offsets from `spi_host_reg_pkg.sv`, never assume NumCS |
| CRC mismatch for images larger than 5 words | `wire spi_io1` in testbench had no driver — stuck at 0 in QSPI TX mode, corrupting addresses where bit 5 or bit 1 is 1 | Add `spi_sd_en_o[1] ? spi_sd_o[1] : 1'bz` to the io1 wire declaration |
| Second `spi_rx_byte()` call hangs forever | RXDATA is a FIFO window — one 32-bit read pops all 4 bytes at once | Read one 32-bit word, extract bytes with shifts |
| MAGIC reads as `0xC0DE0000` after changing dummy count | dummy=8 means 8 SPI clock cycles, not 8 bytes — changing it breaks the flash model alignment | Leave dummy segment length at 8, it matches `latency=8` in spiflash.v |
| `spi_wait_ready()` returns but RXDATA is empty | READY=1 means the command queue has space, not that the transaction is done — ACTIVE must also be 0 | Poll `!(READY) \|\| ACTIVE` not just `!READY` |
