The SPI Host is driven by ibex core to read application image from external flash over QSPI and copy it into SRAM so that the Ibex can boot

Initializing the SPI sequence:
reset: using the control registers
control registers: bit 30 for reset and then writing 0 to stop reset 