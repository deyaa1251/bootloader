# VTX Processing System — Firmware Documentation

This is the firmware documentation for the VTX Processing System. It covers the
hardware IP blocks integrated in the SoC, how to interact with them from software,
and how to debug the system using the RISC-V debug infrastructure.

---

## Peripherals

| Peripheral | Status | Description |
|------------|--------|-------------|
| [SPI Host](spi.md) | Available | SPI flash bootloader and host controller |
| [Debug Module (rv_dm)](rv_dm.md) | Available | RISC-V JTAG debug module, GDB integration |
| UART | Coming soon | Serial communication |
| I2C | Coming soon | I2C host controller |
| Interrupt Controller | Coming soon | RISC-V PLIC interrupt management |
| GPIO | Coming soon | General purpose I/O |
| Power Manager | Coming soon | Power sequencing and reset control |
| Cephyros | Coming soon | |
