/* SD card driver over SPI1 (SD_CS pin) */
#ifndef SD_SPI_H
#define SD_SPI_H

#include <stdint.h>

#define SD_BLOCK_SIZE 512U

typedef enum {
  SD_TYPE_NONE = 0,
  SD_TYPE_SDSC,   /* byte addressed, up to 2 GB */
  SD_TYPE_SDHC    /* block addressed, SDHC / SDXC */
} sd_type_t;

/* All functions returning int: 0 = OK, -1 = error */
int       sd_init(void);
void      sd_set_clock(uint32_t prescaler);   /* SPI_BAUDRATEPRESCALER_x */
int       sd_spi_dma_isr(void);               /* from the DMA1 channel 2/3 interrupt: 0 not ours, 1 handled, 2 handled and a task must run */
void      sd_set_dma(uint8_t on);            /* 0 frees DMA1 channel 2 for the audio; blocks then go by polling. Call with the SD mutex held. */
sd_type_t sd_type(void);
uint32_t  sd_sector_count(void);
int       sd_read_cid(uint8_t cid[16]);
int       sd_read_block(uint32_t lba, uint8_t *buf);
int       sd_write_block(uint32_t lba, const uint8_t *buf);
int       sd_read_blocks(uint32_t lba, uint8_t *buf, uint32_t count);          /* CMD18 */
int       sd_write_blocks(uint32_t lba, const uint8_t *buf, uint32_t count);   /* CMD25 */
int       sd_sync(void);

#endif
