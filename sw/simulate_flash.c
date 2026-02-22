#include <stdint.h>

// SPI
#define SPI_HOST_CONFIGOPTS (0x18)
#define SPI_HOST_STATUS (0x14)
#define SPI_HOST_CONTROL (0x10)
#define SPI_HOST_TXDATA (0x28)
#define SPI_HOST_CSID (0x1C)
#define SPI_HOST_COMMAND (0x20)
#define SPI_HOST_RXDATA (0x24)
#define SPI_BASE 0x40300000u
#define SPI_REG(offset)   (SPI_BASE + (offset))
#define DEV_WRITE(off, val) (*(volatile uint32_t *)(SPI_BASE + (off)) = (val))
#define DEV_READ(off)       (*(volatile uint32_t *)(SPI_BASE + (off)))
#define CTRL_SPIEN (1u << 31)
#define CTRL_OUTEN (1u << 29)
#define CLKDIV ((50000000/(2*1000000) - 1))

// UART
#define UART_BASE       0x80000000u
#define UART_CTRL_REG   0x10
#define UART_STATUS_REG 0x14
#define UART_TX_REG     0x1C
#define UART_TX_FULL    (1u << 0)
#define BAUD_RATE       921600
#define SYSCLK_FREQ     50000000

#define UART_WRITE(off, val) (*(volatile uint32_t *)(UART_BASE + (off)) = (val))
#define UART_READ(off)       (*(volatile uint32_t *)(UART_BASE + (off)))




void spi_wait_ready(){
    uint32_t status;
    do {
        status = DEV_READ(SPI_HOST_STATUS);
    } while (!(status&(1u<< 31)) || status&(1u<<30));
}

void spi_enable(){

    DEV_WRITE(SPI_HOST_CONTROL, CTRL_SPIEN | CTRL_OUTEN);
    spi_wait_ready();
}


void spi_configure(){
    uint32_t configopts = CLKDIV | (0xF << 16) | (0xF << 20) | (0xF << 24);
    DEV_WRITE(SPI_HOST_CONFIGOPTS, configopts);
    spi_wait_ready();
}

void spi_reset(){
    DEV_WRITE(SPI_HOST_CONTROL, (0x1 << 30));
    DEV_WRITE(SPI_HOST_CONTROL, (0x0 << 30));
    spi_wait_ready();
}



void spi_init(){
    spi_reset();
    spi_configure();
    spi_enable();
}


void spi_transmit_byte(uint8_t byte){
    uint32_t status;
    do{
        status = DEV_READ(SPI_HOST_STATUS);
    }while((status & (1u << 29)));
    DEV_WRITE(SPI_HOST_TXDATA, byte);
}

void spi_send_command(uint16_t len, uint8_t segment, uint8_t speed, uint8_t direction){
    uint32_t command;
    if (segment) {
    command = (direction << 12) | (speed << 10) | (0x1 << 9) | ((len - 1)<< 0);
    }
    else{
    command = (direction << 12) | (speed << 10) | (0x0 << 9) | ((len -1)<< 0); 
    }
    //WRITE 1 TO CISD TO COMMUNICATE WITH FLASH
    DEV_WRITE(SPI_HOST_CSID, 0x0);
    DEV_WRITE(SPI_HOST_COMMAND, command);
    spi_wait_ready();
}

void spi_recieve_command(uint16_t len, uint8_t speed){
    uint32_t command = (0x1 << 12) | (speed << 10) | (0x0 << 9) | ((len -1) << 0); 

    DEV_WRITE(SPI_HOST_CSID, 0x0);
    DEV_WRITE(SPI_HOST_COMMAND, command);
    spi_wait_ready();
}

uint32_t spi_read_rxdata(){
    uint32_t recieved = DEV_READ(SPI_HOST_RXDATA);
    recieved = __builtin_bswap32(recieved);
    return recieved;
}
void uart_init(){
    uint32_t nco = (uint32_t)(((uint64_t)BAUD_RATE << 20) / SYSCLK_FREQ);
    UART_WRITE(UART_CTRL_REG, (nco << 16) | 0x3u);
}

void uart_putc(char c){
    while (UART_READ(UART_STATUS_REG) & UART_TX_FULL);
    UART_WRITE(UART_TX_REG, c);
}

void uart_print(const char *s){
    while (*s) uart_putc(*s++);
}

void print_hex32(uint32_t val){
    const char hex[] = "0123456789ABCDEF";
    for (int i = 28; i >= 0; i -= 4)
        uart_putc(hex[(val >> i) & 0xF]);
}

void transmit_on_quad(){

}




void main(){
    uart_init();
    spi_init();

    // Power up flash
    spi_transmit_byte(0xab);
    spi_send_command(1, 0, 0, 2);

    // Send READ command + address 0x000000
    spi_transmit_byte(0xEB);
    spi_send_command(1, 1, 0, 2);

    spi_transmit_byte(0x00);
    spi_transmit_byte(0x00);
    spi_transmit_byte(0x00);
    spi_transmit_byte(0x00);
    spi_send_command(4, 1, 2, 2);


    // Dummy cycles 
    spi_send_command(8, 1, 2, 0);
    // Clock in 4 bytes from flash
    spi_recieve_command(4, 2);
    uint32_t received = spi_read_rxdata();

    // Print result
    uart_print("R=");
    print_hex32(received);
    uart_putc('\n');

    // PASS/FAIL
    if (received == 0xDEADBEEF)
        uart_print("PASS\n");
    else
        uart_print("FAIL\n");

}