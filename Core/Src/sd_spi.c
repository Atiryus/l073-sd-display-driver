/* SD card driver over SPI1 (SD_CS pin) */
#include <string.h>
#include "main.h"
#include "sd_spi.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

extern SPI_HandleTypeDef hspi1;

#define CMD0    0U    /* GO_IDLE_STATE */
#define CMD8    8U    /* SEND_IF_COND */
#define CMD9    9U    /* SEND_CSD */
#define CMD10   10U   /* SEND_CID */
#define CMD16   16U   /* SET_BLOCKLEN */
#define CMD12   12U   /* STOP_TRANSMISSION */
#define CMD17   17U   /* READ_SINGLE_BLOCK */
#define CMD18   18U   /* READ_MULTIPLE_BLOCK */
#define CMD24   24U   /* WRITE_BLOCK */
#define CMD25   25U   /* WRITE_MULTIPLE_BLOCK */
#define CMD55   55U   /* APP_CMD */
#define CMD58   58U   /* READ_OCR */
#define ACMD23  23U   /* SET_WR_BLK_ERASE_COUNT */
#define ACMD41  41U   /* SD_SEND_OP_COND */

#define TOKEN_DATA        0xFEU   /* start of a single block */
#define TOKEN_DATA_MULTI  0xFCU   /* start of a block in a multiple block write */
#define TOKEN_STOP_TRAN   0xFDU   /* end of a multiple block write */

static sd_type_t type = SD_TYPE_NONE;
static volatile uint8_t dma_enabled = 1;
static uint32_t  sectors;

#define DMA_MIN_LEN  64U    /* shorter transfers are not worth the set-up */

void sd_set_dma(uint8_t on)
{
  dma_enabled = on;
}

static SemaphoreHandle_t dma_done;          /* given by the DMA interrupt when a block has arrived */
static volatile uint8_t dma_waiting;

/* Called from DMA1_Channel2_3_IRQHandler (it lives in audio.c, which shares channel 2).
 * Returns 0 if the interrupt is not ours, 1 if it was, 2 if it was and a task must run now. */
int sd_spi_dma_isr(void)
{
  BaseType_t woken = pdFALSE;

  if (!dma_waiting) return 0;
  DMA1->IFCR = DMA_IFCR_CTCIF2;
  DMA1_Channel2->CCR &= ~DMA_CCR_TCIE;
  dma_waiting = 0;
  xSemaphoreGiveFromISR(dma_done, &woken);
  return woken ? 2 : 1;
}

/* SPI1 on DMA1: channel 2 = RX, channel 3 = TX (request 1 on both). Always runs both
 * directions: a missing buffer becomes a single dummy byte that is not incremented.
 * Once the scheduler runs, the task sleeps until the DMA interrupt (other tasks get the CPU
 * meanwhile); before that, e.g. in sd_init(), it polls the flag. */
static int spi_dma_exchange(const uint8_t *tx, uint8_t *rx, uint16_t len)
{
  static const uint8_t ones = 0xFF;
  static uint8_t sink;
  SPI_TypeDef *spi = hspi1.Instance;
  uint32_t guard = 2000000U;
  uint8_t sleep = (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);

  __HAL_RCC_DMA1_CLK_ENABLE();
  MODIFY_REG(DMA1_CSELR->CSELR, DMA_CSELR_C2S | DMA_CSELR_C3S, (1U << DMA_CSELR_C2S_Pos) | (1U << DMA_CSELR_C3S_Pos));   /* every time: the audio takes channel 2 */
  if (sleep && !dma_done) {
    dma_done = xSemaphoreCreateBinary();
    HAL_NVIC_SetPriority(DMA1_Channel2_3_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(DMA1_Channel2_3_IRQn);
  }
  if (!dma_done) sleep = 0;
  if (sleep) xSemaphoreTake(dma_done, 0);                    /* forget an old, unused signal */

  DMA1_Channel2->CCR = 0;
  DMA1_Channel3->CCR = 0;
  DMA1->IFCR = DMA_IFCR_CGIF2 | DMA_IFCR_CGIF3;
  DMA1_Channel2->CPAR = (uint32_t)&spi->DR;
  DMA1_Channel2->CMAR = (uint32_t)(rx ? rx : &sink);
  DMA1_Channel2->CNDTR = len;
  DMA1_Channel3->CPAR = (uint32_t)&spi->DR;
  DMA1_Channel3->CMAR = (uint32_t)(tx ? tx : &ones);
  DMA1_Channel3->CNDTR = len;
  dma_waiting = sleep;
  DMA1_Channel2->CCR = DMA_CCR_PL_1 | (rx ? DMA_CCR_MINC : 0U) | (sleep ? DMA_CCR_TCIE : 0U) | DMA_CCR_EN;
  DMA1_Channel3->CCR = DMA_CCR_PL_1 | DMA_CCR_DIR | (tx ? DMA_CCR_MINC : 0U) | DMA_CCR_EN;

  SET_BIT(spi->CR2, SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN);
  if (sleep) {
    if (xSemaphoreTake(dma_done, pdMS_TO_TICKS(50)) != pdTRUE) guard = 0;
    dma_waiting = 0;
  } else {
    while (!(DMA1->ISR & DMA_ISR_TCIF2)) if (--guard == 0) break;
  }
  CLEAR_BIT(spi->CR2, SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN);
  while (spi->SR & SPI_SR_BSY) {}
  DMA1_Channel2->CCR = 0;
  DMA1_Channel3->CCR = 0;
  return guard ? 0 : -1;
}
/* Exchanges len bytes on SPI1 by polling the registers (much faster than the HAL calls),
 * or by DMA for whole blocks.
 * tx == NULL sends 0xFF, rx == NULL drops the received bytes. Returns 0, or -1 on timeout. */
__attribute__((optimize("O2"))) static int spi_exchange(const uint8_t *tx, uint8_t *rx, uint16_t len)
{
  SPI_TypeDef *spi = hspi1.Instance;
  __IO uint8_t *dr = (__IO uint8_t *)&spi->DR;

  if (dma_enabled && len >= DMA_MIN_LEN) return spi_dma_exchange(tx, rx, len);

  for (uint16_t i = 0; i < len; i++) {
    uint32_t guard = 100000U;
    while (!(spi->SR & SPI_SR_TXE)) if (--guard == 0) return -1;
    *dr = tx ? tx[i] : 0xFF;
    guard = 100000U;
    while (!(spi->SR & SPI_SR_RXNE)) if (--guard == 0) return -1;
    uint8_t in = *dr;
    if (rx) rx[i] = in;
  }
  return 0;
}

static uint8_t xfer(uint8_t out)
{
  uint8_t in = 0xFF;
  spi_exchange(&out, &in, 1);
  return in;
}

void sd_set_clock(uint32_t prescaler)
{
  __HAL_SPI_DISABLE(&hspi1);
  MODIFY_REG(hspi1.Instance->CR1, SPI_CR1_BR, prescaler);
  __HAL_SPI_ENABLE(&hspi1);
}

static void deselect(void)
{
  HAL_GPIO_WritePin(SD_CS_GPIO_Port, SD_CS_Pin, GPIO_PIN_SET);
  xfer(0xFF);   /* extra clocks so the card releases MISO */
}

static int wait_ready(uint32_t timeout_ms)
{
  uint32_t start = HAL_GetTick();
  do {
    if (xfer(0xFF) == 0xFF) return 0;
  } while (HAL_GetTick() - start < timeout_ms);
  return -1;
}

/* Selects the card, sends a command and returns R1. CS stays low. */
static uint8_t command(uint8_t cmd, uint32_t arg)
{
  uint8_t r1, crc = 0x01;

  if (cmd != CMD12) {   /* CMD12 must be sent inside the running transfer: CS stays low */
    deselect();
    HAL_GPIO_WritePin(SD_CS_GPIO_Port, SD_CS_Pin, GPIO_PIN_RESET);
    if (cmd != CMD0 && wait_ready(500) != 0) return 0xFF;
  }

  if (cmd == CMD0) crc = 0x95;   /* CRC is checked only for CMD0 and CMD8 */
  if (cmd == CMD8) crc = 0x87;

  xfer(0x40 | cmd);
  xfer(arg >> 24);
  xfer(arg >> 16);
  xfer(arg >> 8);
  xfer(arg);
  xfer(crc);
  if (cmd == CMD12) xfer(0xFF);   /* skip the stuff byte after STOP_TRANSMISSION */

  for (int i = 0; i < 10; i++) {
    r1 = xfer(0xFF);
    if ((r1 & 0x80) == 0) return r1;
  }
  return 0xFF;
}

static int read_data(uint8_t *buf, uint16_t len)
{
  uint32_t start = HAL_GetTick();
  uint8_t token;

  do {
    token = xfer(0xFF);
  } while (token == 0xFF && HAL_GetTick() - start < 200);
  if (token != TOKEN_DATA) return -1;

  if (spi_exchange(NULL, buf, len) != 0) return -1;   /* MOSI stays high while receiving */
  xfer(0xFF);               /* CRC, not checked */
  xfer(0xFF);
  return 0;
}

static uint32_t lba_to_address(uint32_t lba)
{
  return (type == SD_TYPE_SDHC) ? lba : lba * SD_BLOCK_SIZE;
}

static int read_register(uint8_t cmd, uint8_t reg[16])
{
  int result = -1;
  if (command(cmd, 0) == 0) result = read_data(reg, 16);
  deselect();
  return result;
}

int sd_init(void)
{
  uint8_t ocr[4], csd[16], r1;
  uint32_t start;
  int v2 = 0;

  type = SD_TYPE_NONE;
  sectors = 0;
  sd_set_clock(SPI_BAUDRATEPRESCALER_128);   /* 250 kHz during identification */

  HAL_Delay(10);
  HAL_GPIO_WritePin(SD_CS_GPIO_Port, SD_CS_Pin, GPIO_PIN_SET);
  for (int i = 0; i < 10; i++) xfer(0xFF);    /* at least 74 clocks */

  for (int i = 0; ; i++) {
    if (command(CMD0, 0) == 0x01) break;
    if (i == 10) goto fail;
  }

  if (command(CMD8, 0x1AA) == 0x01) {         /* SD version 2 or later */
    for (int i = 0; i < 4; i++) ocr[i] = xfer(0xFF);
    if (ocr[2] != 0x01 || ocr[3] != 0xAA) goto fail;
    v2 = 1;
  }

  start = HAL_GetTick();
  do {
    command(CMD55, 0);
    r1 = command(ACMD41, v2 ? 0x40000000UL : 0);
  } while (r1 != 0 && HAL_GetTick() - start < 1000);
  if (r1 != 0) goto fail;

  type = SD_TYPE_SDSC;
  if (v2) {
    if (command(CMD58, 0) != 0) goto fail;
    for (int i = 0; i < 4; i++) ocr[i] = xfer(0xFF);
    if (ocr[0] & 0x40) type = SD_TYPE_SDHC;
  }
  if (type == SD_TYPE_SDSC && command(CMD16, SD_BLOCK_SIZE) != 0) goto fail;
  deselect();

  sd_set_clock(SPI_BAUDRATEPRESCALER_8);     /* 4 MHz, safe with jumper wires */

  if (read_register(CMD9, csd) != 0) goto fail;
  if ((csd[0] >> 6) == 1) {                   /* CSD version 2 */
    uint32_t c_size = ((uint32_t)(csd[7] & 0x3F) << 16) | ((uint32_t)csd[8] << 8) | csd[9];
    sectors = (c_size + 1) * 1024;
  } else {                                    /* CSD version 1 */
    uint32_t c_size = ((uint32_t)(csd[6] & 0x03) << 10) | ((uint32_t)csd[7] << 2) | (csd[8] >> 6);
    uint32_t mult = ((csd[9] & 0x03) << 1) | (csd[10] >> 7);
    uint32_t bl_len = csd[5] & 0x0F;
    sectors = (c_size + 1) << (mult + 2 + bl_len - 9);
  }
  return 0;

fail:
  deselect();
  type = SD_TYPE_NONE;
  return -1;
}

sd_type_t sd_type(void)
{
  return type;
}

uint32_t sd_sector_count(void)
{
  return sectors;
}

int sd_read_cid(uint8_t cid[16])
{
  return read_register(CMD10, cid);
}

int sd_read_block(uint32_t lba, uint8_t *buf)
{
  int result = -1;
  if (command(CMD17, lba_to_address(lba)) == 0) result = read_data(buf, SD_BLOCK_SIZE);
  deselect();
  return result;
}

int sd_write_block(uint32_t lba, const uint8_t *buf)
{
  int result = -1;
  if (command(CMD24, lba_to_address(lba)) == 0) {
    xfer(0xFF);
    xfer(TOKEN_DATA);
    if (spi_exchange(buf, NULL, SD_BLOCK_SIZE) == 0) {
      xfer(0xFF);   /* dummy CRC */
      xfer(0xFF);
      if ((xfer(0xFF) & 0x1F) == 0x05 && wait_ready(500) == 0) result = 0;
    }
  }
  deselect();
  return result;
}

int sd_read_blocks(uint32_t lba, uint8_t *buf, uint32_t count)
{
  int result = 0;

  if (count == 1) return sd_read_block(lba, buf);
  if (command(CMD18, lba_to_address(lba)) != 0) {
    deselect();
    return -1;
  }
  for (; count > 0; count--, buf += SD_BLOCK_SIZE) {
    if (read_data(buf, SD_BLOCK_SIZE) != 0) {
      result = -1;
      break;
    }
  }
  command(CMD12, 0);
  if (wait_ready(500) != 0) result = -1;
  deselect();
  return result;
}

static int write_data_block(const uint8_t *buf, uint8_t token)
{
  if (wait_ready(500) != 0) return -1;
  xfer(token);
  if (spi_exchange(buf, NULL, SD_BLOCK_SIZE) != 0) return -1;
  xfer(0xFF);   /* dummy CRC */
  xfer(0xFF);
  return ((xfer(0xFF) & 0x1F) == 0x05) ? 0 : -1;
}

int sd_write_blocks(uint32_t lba, const uint8_t *buf, uint32_t count)
{
  int result = 0;

  if (count == 1) return sd_write_block(lba, buf);
  command(CMD55, 0);
  command(ACMD23, count);   /* tell the card how many blocks to pre-erase */
  if (command(CMD25, lba_to_address(lba)) != 0) {
    deselect();
    return -1;
  }
  for (; count > 0; count--, buf += SD_BLOCK_SIZE) {
    if (write_data_block(buf, TOKEN_DATA_MULTI) != 0) {
      result = -1;
      break;
    }
  }
  if (wait_ready(500) != 0) result = -1;
  xfer(TOKEN_STOP_TRAN);
  xfer(0xFF);
  if (wait_ready(500) != 0) result = -1;
  deselect();
  return result;
}

int sd_sync(void)
{
  int result;
  HAL_GPIO_WritePin(SD_CS_GPIO_Port, SD_CS_Pin, GPIO_PIN_RESET);
  result = wait_ready(500);
  deselect();
  return result;
}
