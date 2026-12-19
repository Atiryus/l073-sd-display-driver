#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "main.h"
#include "fatfs.h"
#include "FreeRTOS.h"
#include "task.h"
#include "sd_app.h"
#include "sd_spi.h"
#include "rtos_app.h"
#include "audio.h"

extern UART_HandleTypeDef huart2;

#define HALF_SAMPLES   256U             /* one half of the double buffer: 5 ms at 48 kHz */
#define MID            2048U            /* DAC value for silence */
#define DMA_CHANNEL    DMA1_Channel2    /* the only channel that takes the DAC request (9); the SD driver gives it up meanwhile */
#define DMA_SELECTOR   (9U << 4)        /* bits 7..4 of CSELR */
#define DMA_SEL_MASK   (0xFU << 4)

#define NB_HALF0       1U               /* task notification bits */
#define NB_HALF1       2U
#define NB_COMMAND     4U

TaskHandle_t audio_handle;
volatile uint32_t audio_underruns;

static uint16_t dac_buf[2U * HALF_SAMPLES];
static uint8_t  raw[512];
static FIL      wav_file;                /* its own file object: the display uses USERFile */
static uint8_t  volume = 4;
static volatile uint8_t request;         /* 1 = play, 2 = stop */
static volatile uint8_t request_index;

static uint8_t  playing, channels, bits;
static uint32_t frames_left;
static uint8_t  silent_halves;

static void print(const char *fmt, ...)
{
  char line[96];
  va_list args;

  va_start(args, fmt);
  vsnprintf(line, sizeof line, fmt, args);
  va_end(args);
  HAL_UART_Transmit(&huart2, (uint8_t *)line, strlen(line), 200);
}

/* ---- hardware ---------------------------------------------------------------------- */

void DMA1_Channel2_3_IRQHandler(void)
{
  uint32_t isr = DMA1->ISR, bits_set = 0;
  BaseType_t woken = pdFALSE;
  int sd = sd_spi_dma_isr();                 /* channel 2 also carries the SD card's SPI receive */

  if (sd) {
    portYIELD_FROM_ISR(sd == 2);
    return;
  }
  if (isr & DMA_ISR_HTIF2) { DMA1->IFCR = DMA_IFCR_CHTIF2; bits_set |= NB_HALF0; }   /* first half played: refill it */
  if (isr & DMA_ISR_TCIF2) { DMA1->IFCR = DMA_IFCR_CTCIF2; bits_set |= NB_HALF1; }
  if (bits_set) xTaskNotifyFromISR(audio_handle, bits_set, eSetBits, &woken);
  portYIELD_FROM_ISR(woken);
}

static void hw_start(uint32_t rate)
{
  GPIO_InitTypeDef gpio = {0};

  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_DAC_CLK_ENABLE();
  __HAL_RCC_TIM6_CLK_ENABLE();
  __HAL_RCC_DMA1_CLK_ENABLE();

  gpio.Pin = GPIO_PIN_4;
  gpio.Mode = GPIO_MODE_ANALOG;
  gpio.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &gpio);

  DAC->CR = DAC_CR_EN1;
  DAC->DHR12R1 = MID;
  DAC->CR = DAC_CR_EN1 | DAC_CR_TEN1 | DAC_CR_DMAEN1;       /* trigger source 000 = TIM6 TRGO */

  DMA_CHANNEL->CCR = 0;
  MODIFY_REG(DMA1_CSELR->CSELR, DMA_SEL_MASK, DMA_SELECTOR);
  DMA1->IFCR = DMA_IFCR_CGIF2;
  DMA_CHANNEL->CPAR = (uint32_t)&DAC->DHR12R1;
  DMA_CHANNEL->CMAR = (uint32_t)dac_buf;
  DMA_CHANNEL->CNDTR = 2U * HALF_SAMPLES;
  DMA_CHANNEL->CCR = DMA_CCR_PL_1 | DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_DIR | DMA_CCR_MSIZE_0 | DMA_CCR_PSIZE_0 |
                     DMA_CCR_HTIE | DMA_CCR_TCIE | DMA_CCR_EN;
  HAL_NVIC_SetPriority(DMA1_Channel2_3_IRQn, 1, 0);
  HAL_NVIC_EnableIRQ(DMA1_Channel2_3_IRQn);

  TIM6->CR1 = 0;
  TIM6->PSC = 0;
  TIM6->ARR = (SystemCoreClock + rate / 2U) / rate - 1U;
  TIM6->EGR = TIM_EGR_UG;
  TIM6->CR2 = TIM_CR2_MMS_1;                                 /* update event -> TRGO */
  TIM6->CR1 = TIM_CR1_CEN;
}

static void hw_stop(void)
{
  TIM6->CR1 = 0;
  DMA_CHANNEL->CCR = 0;
  DAC->CR = 0;               /* off: PA4 floats again. A driven output passes supply and display noise on to the amplifier */
}

uint16_t audio_dac_value(void)
{
  return (uint16_t)DAC->DOR1;
}

/* ---- WAV file ---------------------------------------------------------------------- */

static uint32_t le32(const uint8_t *p)
{
  return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint8_t is_wav(const FILINFO *info)
{
  size_t n = strlen(info->fname);

  if (info->fattrib & (AM_DIR | AM_HID | AM_SYS)) return 0;
  return n > 4U && strcmp(info->fname + n - 4U, ".WAV") == 0;
}

/* Opens WAV number `index` and finds its data. Returns the sample rate, 0 on failure.
 * Call with the SD mutex held. */
static uint32_t open_wav(uint8_t index, char *name_out)
{
  DIR dir;
  FILINFO info;
  uint8_t count = 0, wanted;
  uint8_t header[16];
  UINT got;
  uint32_t rate = 0;
  uint8_t have_format = 0;

  if (sd_info.fs_type == 0 || f_opendir(&dir, USERPath) != FR_OK) return 0;
  while (f_readdir(&dir, &info) == FR_OK && info.fname[0] != 0) {      /* count */
    if (is_wav(&info) && count < 255U) count++;
  }
  if (count == 0) { f_closedir(&dir); return 0; }
  wanted = index % count;
  f_rewinddir(&dir);
  for (count = 0; f_readdir(&dir, &info) == FR_OK && info.fname[0] != 0; ) {
    if (is_wav(&info) && count++ == wanted) break;
  }
  f_closedir(&dir);
  strcpy(name_out, info.fname);

  if (f_open(&wav_file, info.fname, FA_READ) != FR_OK) return 0;
  if (f_read(&wav_file, header, 12, &got) != FR_OK || got != 12U || memcmp(header, "RIFF", 4) != 0 ||
      memcmp(header + 8, "WAVE", 4) != 0) goto fail;

  for (;;) {                                                           /* walk the chunks */
    uint32_t size, next;

    if (f_read(&wav_file, header, 8, &got) != FR_OK || got != 8U) goto fail;
    size = le32(header + 4);
    next = f_tell(&wav_file) + size + (size & 1U);
    if (memcmp(header, "fmt ", 4) == 0 && size >= 16U) {
      if (f_read(&wav_file, header, 16, &got) != FR_OK || got != 16U) goto fail;
      channels = header[2];
      rate = le32(header + 4);
      bits = header[14];
      have_format = (header[0] == 1U && header[1] == 0U && (channels == 1U || channels == 2U) && (bits == 8U || bits == 16U));
      if (!have_format) goto fail;                                     /* PCM, 8 / 16 bit, mono / stereo only */
    } else if (memcmp(header, "data", 4) == 0) {
      if (!have_format) goto fail;
      frames_left = size / (channels * (bits / 8U));
      return rate;
    }
    if (f_lseek(&wav_file, next) != FR_OK) goto fail;
  }

fail:
  f_close(&wav_file);
  return 0;
}

static void convert(const uint8_t *src, uint16_t *dst, uint32_t frames)
{
  for (uint32_t i = 0; i < frames; i++) {
    int32_t sample;

    if (bits == 8U) {
      sample = ((int32_t)src[0] - 128) << 4;
      if (channels == 2U) sample = (sample + (((int32_t)src[1] - 128) << 4)) / 2;
      src += channels;
    } else {
      sample = (int16_t)(src[0] | (src[1] << 8)) >> 4;
      if (channels == 2U) sample = (sample + ((int16_t)(src[2] | (src[3] << 8)) >> 4)) / 2;
      src += 2U * channels;
    }
    sample = (int32_t)MID + sample * volume / 100;
    dst[i] = (uint16_t)(sample < 0 ? 0 : sample > 4095 ? 4095 : sample);
  }
}

/* Fills one half of the buffer from the file, silence after the end. Returns the real samples. */
static uint16_t fill(uint16_t *dst)
{
  uint16_t done = 0;
  uint32_t frame_bytes = channels * (bits / 8U);

  while (done < HALF_SAMPLES && frames_left) {
    uint32_t want = HALF_SAMPLES - done;
    UINT got = 0;
    FRESULT res;

    if (want > frames_left) want = frames_left;
    if (want > sizeof raw / frame_bytes) want = sizeof raw / frame_bytes;
    rtos_sd_lock();
    res = f_read(&wav_file, raw, want * frame_bytes, &got);
    rtos_sd_unlock();
    if (res != FR_OK || got < frame_bytes) { frames_left = 0; break; }
    convert(raw, dst + done, got / frame_bytes);
    done += got / frame_bytes;
    frames_left -= got / frame_bytes;
  }
  for (uint16_t i = done; i < HALF_SAMPLES; i++) dst[i] = MID;
  return done;
}

/* ---- task -------------------------------------------------------------------------- */

static void stop_playback(void)
{
  if (!playing) return;
  hw_stop();
  rtos_sd_lock();
  sd_set_dma(1);
  f_close(&wav_file);
  rtos_sd_unlock();
  playing = 0;
}

static void start_playback(uint8_t index)
{
  char name[13];
  uint32_t rate;

  rtos_sd_lock();
  rate = open_wav(index, name);
  rtos_sd_unlock();
  if (rate == 0) {
    print("Audio: no playable WAV file (PCM 8 or 16 bit, mono or stereo)\r\n");
    return;
  }
  print("Audio: %s, %lu Hz, %u bit, %u channel(s), volume %u %%\r\n", name, rate, bits, channels, volume);
  silent_halves = 0;
  fill(dac_buf);
  fill(dac_buf + HALF_SAMPLES);
  playing = 1;
  rtos_sd_lock();
  sd_set_dma(0);                              /* DMA1 channel 2 now belongs to the DAC */
  rtos_sd_unlock();
  hw_start(rate);
}

static void audio_task(void *arg)
{
  uint32_t notified;

  (void)arg;
  for (;;) {
    xTaskNotifyWait(0, 0xFFFFFFFFU, &notified, portMAX_DELAY);
    if (notified & NB_COMMAND) {
      uint8_t what = request;
      stop_playback();
      if (what == 1U) start_playback(request_index);
      continue;
    }
    if (!playing) continue;
    if ((notified & (NB_HALF0 | NB_HALF1)) == (NB_HALF0 | NB_HALF1)) audio_underruns++;   /* a whole half was missed */
    for (uint8_t half = 0; half < 2U; half++) {
      if (notified & (half ? NB_HALF1 : NB_HALF0)) {
        if (fill(dac_buf + half * HALF_SAMPLES) == 0 && ++silent_halves >= 2U) {   /* the end has been played */
          stop_playback();
          print("Audio: done\r\n");
          break;
        }
      }
    }
  }
}

void audio_start(void)
{
  if (xTaskCreate(audio_task, "audio", 256, NULL, 3, &audio_handle) != pdPASS) Error_Handler();
}

void audio_play(uint8_t index)
{
  request_index = index;
  request = 1;
  xTaskNotify(audio_handle, NB_COMMAND, eSetBits);
}

void audio_stop(void)
{
  request = 2;
  xTaskNotify(audio_handle, NB_COMMAND, eSetBits);
}

uint8_t audio_volume_step(int8_t delta)
{
  int16_t value = (int16_t)volume + delta;

  volume = (uint8_t)(value < 0 ? 0 : value > 100 ? 100 : value);
  return volume;
}
