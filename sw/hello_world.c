#define UART_BASE (0x80000000)
#define SPI_HOST_BASE (0x40300000)

#define UART_CTRL_REG (0x10)
#define UART_STATUS_REG (0x14)
#define UART_TX_REG (0x1C)
#define UART_STATUS_TX_FULL (1)  // bit 0: TXFULL (bit 1 is RXFULL — do not confuse)

#define BAUD_RATE    (921600)
#define SYSCLK_FREQ  (50000000)
#define SPI_CLK_FREQ (1000000)  // 1 MHz SPI clock

// SPI Host Registers — offsets verified against spi_host_reg_pkg.sv (NumCS=1)
// and https://opentitan.org/book/hw/ip/spi_host/doc/registers.html
#define SPI_HOST_INTR_STATE     (0x00)
#define SPI_HOST_INTR_ENABLE    (0x04)
#define SPI_HOST_INTR_TEST      (0x08)
#define SPI_HOST_ALERT_TEST     (0x0C)
#define SPI_HOST_CONTROL        (0x10)
#define SPI_HOST_STATUS         (0x14)
// CONFIGOPTS is a multireg with NumCS entries. NumCS=1 → only index 0 at 0x18.
#define SPI_HOST_CONFIGOPTS(n)  (0x18 + ((n) * 4))
#define SPI_HOST_CSID           (0x1C)  // fixed: was 0x28 (assumed NumCS=4)
#define SPI_HOST_COMMAND        (0x20)  // fixed: was 0x2C
#define SPI_HOST_RXDATA         (0x24)  // fixed: was 0x30
#define SPI_HOST_TXDATA         (0x28)  // fixed: was 0x34
#define SPI_HOST_ERROR_ENABLE   (0x2C)
#define SPI_HOST_ERROR_STATUS   (0x30)
#define SPI_HOST_EVENT_ENABLE   (0x34)

// CONTROL register fields
#define CONTROL_RX_WATERMARK_MASK   (0xFF << 0)
#define CONTROL_TX_WATERMARK_MASK   (0xFF << 8)
#define CONTROL_OUTPUT_EN           (1 << 29)
#define CONTROL_SW_RST              (1 << 30)
#define CONTROL_SPIEN               (1 << 31)

// STATUS register fields — bits from spi_host.hjson
// Added by Deyaa Al-khatib 17th of Feb 11PM
#define STATUS_READY        (1u << 31)  // bit 31: ready for new command
#define STATUS_ACTIVE       (1u << 30)  // bit 30: transaction in progress
#define STATUS_TXFULL       (1u << 29)  // bit 29
#define STATUS_TXEMPTY      (1u << 28)  // bit 28
#define STATUS_TXSTALL      (1u << 27)  // bit 27
#define STATUS_TXWM         (1u << 26)  // bit 26
#define STATUS_RXFULL       (1u << 25)  // bit 25
#define STATUS_RXEMPTY      (1u << 24)  // bit 24: RX FIFO empty
#define STATUS_RXSTALL      (1u << 23)  // bit 23
#define STATUS_RXWM         (1u << 20)  // bit 20
// End of the addition

// CONFIGOPTS fields
#define CONFIGOPTS_CLKDIV_MASK      (0xFFFF << 0)
#define CONFIGOPTS_CSNIDLE_MASK     (0xF << 16)
#define CONFIGOPTS_CSNTRAIL_MASK    (0xF << 20)
#define CONFIGOPTS_CSNLEAD_MASK     (0xF << 24)
#define CONFIGOPTS_FULLCYC          (1 << 29)
#define CONFIGOPTS_CPHA             (1u << 30)
#define CONFIGOPTS_CPOL             (1u << 31)

// SPI clock divider: SPI_CLK = SYSCLK / (2 * (CLKDIV + 1))
// → CLKDIV = (SYSCLK / (2 * SPI_CLK)) - 1
#define SPI_CLKDIV  ((SYSCLK_FREQ / (2 * SPI_CLK_FREQ)) - 1)

// CS timing parameters — set conservatively for simulation.
// In production, derive from flash datasheet (tCSH, tCSS, tCSL)
// expressed in SPI clock periods: N = ceil(t_spec / T_SPI_CLK)
#define SPI_CSNIDLE   (0xF)  // CS idle time between transactions
#define SPI_CSNTRAIL  (0xF)  // CS hold time after last SCK edge
#define SPI_CSNLEAD   (0xF)  // CS setup time before first SCK edge

// COMMAND register fields — from spi_host.hjson
// bits[13:12]: DIRECTION, bits[11:10]: SPEED, bit[9]: CSAAT, bits[8:0]: LEN
// Added by Deyaa Al-khatib 17th of Feb 11PM
#define COMMAND_DIRECTION_SHIFT     (12)
#define COMMAND_DIRECTION_MASK      (0x3 << COMMAND_DIRECTION_SHIFT)
#define COMMAND_DIRECTION_DUMMY     (0x0)
#define COMMAND_DIRECTION_RX        (0x1)
#define COMMAND_DIRECTION_TX        (0x2)
#define COMMAND_DIRECTION_BIDIR     (0x3)

#define COMMAND_LEN_SHIFT           (0)
#define COMMAND_LEN_MASK            (0x1FF)  // bits[8:0]

#define COMMAND_CSAAT               (1 << 9)

#define COMMAND_SPEED_SHIFT         (10)
#define COMMAND_SPEED_MASK          (0x3 << COMMAND_SPEED_SHIFT)
#define COMMAND_SPEED_STANDARD      (0x0)
#define COMMAND_SPEED_DUAL          (0x1)
#define COMMAND_SPEED_QUAD          (0x2)
// End of the addition

#include <stdint.h>

#define DEV_WRITE(addr, val) (*((volatile uint32_t *)(addr)) = val)
#define DEV_READ(addr) (*((volatile uint32_t *)(addr)))

typedef void* uart_t;

int uart_init(uart_t uart) {
  uint32_t nco = (uint32_t)(((uint64_t)BAUD_RATE << 20) / SYSCLK_FREQ);
  DEV_WRITE(uart + UART_CTRL_REG, (nco << 16) | 0x3U);
  return 0;
}

void uart_out(uart_t uart, char c) {
  while (DEV_READ(uart + UART_STATUS_REG) & UART_STATUS_TX_FULL) {
  }
  DEV_WRITE(uart + UART_TX_REG, c);
}

void print_hex8(uint8_t val) {
  const char hex[] = "0123456789ABCDEF";
  uart_out((uart_t) UART_BASE, hex[(val >> 4) & 0xF]);
  uart_out((uart_t) UART_BASE, hex[val & 0xF]);
}

void print_hex32(uint32_t val) {
  print_hex8((val >> 24) & 0xFF);
  print_hex8((val >> 16) & 0xFF);
  print_hex8((val >> 8) & 0xFF);
  print_hex8(val & 0xFF);
}

// Added by Deyaa Al-khatib 17th of Feb 11PM

// --- SPI Flash command opcodes (PicoRV32 spiflash model supported set) ---
#define FLASH_CMD_PWRUP  0xAB   // Power up / release from deep power-down
#define FLASH_CMD_READ   0x03   // Read Data (single SPI)

// Helpers
// Added by Deyaa Al-khatib 17th of Feb 11PM
// Wait until SPI host is ready (READY=1) AND not actively running (ACTIVE=0).
// READY alone only means the command queue has room; ACTIVE=0 confirms the
// bus transaction is fully complete and RX data (if any) is in the FIFO.
static void spi_wait_ready(void) {
  uint32_t s;
  do {
    s = DEV_READ(SPI_HOST_BASE + SPI_HOST_STATUS);
  } while (!(s & STATUS_READY) || (s & STATUS_ACTIVE));
}
// End of the addition

// Wait for TX FIFO to have room, then write one byte as the LSB of a TXDATA word.
// NOTE: each DEV_WRITE to TXDATA pushes one 32-bit word into the TX FIFO.
// With BYTEORDER=1 the hardware transmits byte0 (bits[7:0]) first.
// Callers must ensure the number of TXDATA writes matches the number of
// FIFO words that the following COMMAND segment will consume:
//   N_bytes_to_send <= 4  → write ONE word with all bytes packed
//   N_bytes_to_send  > 4  → write ceil(N/4) words
// spi_tx_byte() is only correct for single-byte segments (len=1).
static void spi_tx_byte(uint8_t b) {
  while (DEV_READ(SPI_HOST_BASE + SPI_HOST_STATUS) & STATUS_TXFULL);
  DEV_WRITE(SPI_HOST_BASE + SPI_HOST_TXDATA, (uint32_t)b);
}

// Pack up to 4 bytes into a single TXDATA word and push it.
// With BYTEORDER=1: b0 is transmitted first (LSB of word).
static void spi_tx_pack4(uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3) {
  while (DEV_READ(SPI_HOST_BASE + SPI_HOST_STATUS) & STATUS_TXFULL);
  uint32_t w = ((uint32_t)b3 << 24) | ((uint32_t)b2 << 16) |
               ((uint32_t)b1 <<  8) |  (uint32_t)b0;
  DEV_WRITE(SPI_HOST_BASE + SPI_HOST_TXDATA, w);
}

// TX len bytes, keep CS if csaat=1
static void spi_cmd_tx(uint16_t len, uint8_t csaat) {
  uint32_t cmd = (COMMAND_DIRECTION_TX   << COMMAND_DIRECTION_SHIFT) |
                 (((len - 1) & 0x1FF)    << COMMAND_LEN_SHIFT)       |
                 (csaat ? COMMAND_CSAAT : 0)                          |
                 (COMMAND_SPEED_STANDARD  << COMMAND_SPEED_SHIFT);
  DEV_WRITE(SPI_HOST_BASE + SPI_HOST_COMMAND, cmd);
  spi_wait_ready();
}

// RX len bytes, release CS
static void spi_cmd_rx(uint16_t len) {
  uint32_t cmd = (COMMAND_DIRECTION_RX   << COMMAND_DIRECTION_SHIFT) |
                 (((len - 1) & 0x1FF)    << COMMAND_LEN_SHIFT)       |
                 (COMMAND_SPEED_STANDARD  << COMMAND_SPEED_SHIFT);
  DEV_WRITE(SPI_HOST_BASE + SPI_HOST_COMMAND, cmd);
  spi_wait_ready();
}

// Read one 32-bit word from the RX FIFO (pops 4 bytes at once).
// With BYTEORDER=1: first received byte is in bits[7:0].
static uint32_t spi_rx_word(void) {
  while (DEV_READ(SPI_HOST_BASE + SPI_HOST_STATUS) & STATUS_RXEMPTY);
  return DEV_READ(SPI_HOST_BASE + SPI_HOST_RXDATA);
}

// End of the addition

int main(void) {
  // Added by Deyaa Al-khatib 17th of Feb 11PM

  uart_init((uart_t) UART_BASE);
  uart_out((uart_t) UART_BASE, '\n');

  // --- SPI Host Init ---
  // Assert SW_RST to flush FIFOs and reset internal state, then clear it.
  // Poll READY+!ACTIVE rather than a blind cycle-count delay.
  DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CONTROL, CONTROL_SW_RST);
  DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CONTROL, 0);
  spi_wait_ready();

  uint32_t configopts = (SPI_CLKDIV   <<  0) |   // CLKDIV: derived from SPI_CLK_FREQ
                        (SPI_CSNLEAD  << 24) |   // CS setup before first SCK edge
                        (SPI_CSNTRAIL << 20) |   // CS hold after last SCK edge
                        (SPI_CSNIDLE  << 16);    // CS idle time between transactions
  DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CONFIGOPTS(0), configopts);
  DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CSID, 0);
  DEV_WRITE(SPI_HOST_BASE + SPI_HOST_CONTROL, CONTROL_SPIEN | CONTROL_OUTPUT_EN);
  spi_wait_ready();

  // ---------------------------------------------------------------
  // Step 1: Power up the flash (0xAB — release from deep power-down)
  // spiflash.v requires this before any read command
  // ---------------------------------------------------------------
  spi_tx_byte(FLASH_CMD_PWRUP);
  spi_cmd_tx(1, 0);    // TX 1 byte, release CS

  // ---------------------------------------------------------------
  // Step 2: Read 4 bytes from address 0x000000
  // flash_test.hex pre-loads: DE AD BE EF CA FE BA BE
  // ---------------------------------------------------------------
  uart_out((uart_t) UART_BASE, 'R');
  uart_out((uart_t) UART_BASE, '=');

  // Pack READ opcode + 3-byte address into ONE TXDATA word.
  // With BYTEORDER=1: byte0 (bits[7:0]) is transmitted first.
  // One FIFO word → one spi_cmd_tx(4) word consumed → no stale words left.
  spi_tx_pack4(FLASH_CMD_READ, 0x00, 0x00, 0x00);  // opcode + addr 0x000000
  spi_cmd_tx(4, 1);            // TX opcode + 3-byte addr, keep CS
  spi_cmd_rx(4);               // RX 4 data bytes → 1 word in RX FIFO, release CS

  // Check for SPI errors (overflow, underflow, bad COMMAND, etc.)
  uint32_t errs = DEV_READ(SPI_HOST_BASE + SPI_HOST_ERROR_STATUS);
  if (errs) {
    uart_out((uart_t) UART_BASE, 'E');
    print_hex32(errs);
    uart_out((uart_t) UART_BASE, '\n');
    while (1) {}  // halt on SPI error
  }

  // Each DEV_READ(RXDATA) pops one 32-bit word (4 bytes) from the FIFO.
  // With BYTEORDER=1: first received byte is in bits[7:0].
  uint32_t rxword = spi_rx_word();
  uint8_t rd[4];
  rd[0] = (rxword >>  0) & 0xFF;
  rd[1] = (rxword >>  8) & 0xFF;
  rd[2] = (rxword >> 16) & 0xFF;
  rd[3] = (rxword >> 24) & 0xFF;
  print_hex8(rd[0]);
  print_hex8(rd[1]);
  print_hex8(rd[2]);
  print_hex8(rd[3]);
  uart_out((uart_t) UART_BASE, '\n');

  // ---------------------------------------------------------------
  // Pass/Fail — expected: DE AD BE EF
  // ---------------------------------------------------------------
  int pass = (rd[0] == 0xDE) && (rd[1] == 0xAD) &&
             (rd[2] == 0xBE) && (rd[3] == 0xEF);

  if (pass) {
    uart_out((uart_t) UART_BASE, 'P');
    uart_out((uart_t) UART_BASE, 'A');
    uart_out((uart_t) UART_BASE, 'S');
    uart_out((uart_t) UART_BASE, 'S');
  } else {
    uart_out((uart_t) UART_BASE, 'F');
    uart_out((uart_t) UART_BASE, 'A');
    uart_out((uart_t) UART_BASE, 'I');
    uart_out((uart_t) UART_BASE, 'L');
  }
  uart_out((uart_t) UART_BASE, '\n');

  // End of the addition

  while (1) {}
  return 0;
}
