#include <stdint.h>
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

void spi_send_command(){
    uint32_t command = (0x2 << 12) | (0x0 << 10) | (0x0 << 9) | (0x0 << 0);
    DEV_WRITE(SPI_HOST_COMMAND, command);
    spi_wait_ready();
}



void main(){
    spi_init();
    spi_transmit_byte(0x44);
    spi_send_command();
}