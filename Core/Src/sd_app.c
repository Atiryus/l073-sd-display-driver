#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "main.h"
#include "fatfs.h"
#include "sd_spi.h"
#include "sd_app.h"

extern UART_HandleTypeDef huart2;

sd_info_t sd_info;

#define LOG_LINE "boot\r\n"

static void print(const char *fmt, ...)
{
  char line[96];
  va_list args;

  va_start(args, fmt);
  vsnprintf(line, sizeof line, fmt, args);
  va_end(args);
  HAL_UART_Transmit(&huart2, (uint8_t *)line, strlen(line), 200);
}

static void print_card(void)
{
  uint8_t cid[16];
  uint32_t mb = sd_sector_count() / 2048U;

  sd_info.detected = 1;
  sd_info.sdhc = (sd_type() == SD_TYPE_SDHC);
  sd_info.capacity_mb = mb;

  print("Card type : %s\r\n", sd_type() == SD_TYPE_SDHC ? "SDHC/SDXC" : "SDSC");
  print("Capacity  : %lu MB (%lu.%lu GB, 1 GB = 10^9 bytes)\r\n", mb,
        sd_sector_count() / 1953125U, (sd_sector_count() / 195313U) % 10U);
  if (sd_read_cid(cid) == 0) {
    print("Maker ID  : 0x%02X, name: %.5s\r\n", cid[0], (const char *)&cid[3]);
  }
}

static void print_volume(void)
{
  static const char *const names[] = { "?", "FAT12", "FAT16", "FAT32" };
  FATFS *fs;
  DWORD free_clusters;
  FRESULT res;

  res = f_mount(&USERFatFS, USERPath, 1);
  if (res != FR_OK) {
    print("Mount failed (%d). The card must be FAT16 or FAT32.\r\n", res);
    return;
  }
  res = f_getfree(USERPath, &free_clusters, &fs);
  if (res != FR_OK) {
    print("f_getfree failed (%d)\r\n", res);
    return;
  }
  sd_info.fs_type = fs->fs_type;
  sd_info.total_mb = (fs->n_fatent - 2U) * fs->csize / 2048U;
  sd_info.free_mb = free_clusters * fs->csize / 2048U;
  print("Volume    : %s, total %lu MB, free %lu MB\r\n", names[fs->fs_type],
        sd_info.total_mb, sd_info.free_mb);
}

static void append_log(void)
{
  char line[] = LOG_LINE;
  UINT written = 0;
  FRESULT res;

  res = f_open(&USERFile, "LOG.TXT", FA_OPEN_ALWAYS | FA_WRITE);
  if (res == FR_OK) {
    res = f_lseek(&USERFile, f_size(&USERFile));
    if (res == FR_OK) res = f_write(&USERFile, line, strlen(line), &written);
    if (res == FR_OK) {
      sd_info.boot_count = f_size(&USERFile) / (sizeof LOG_LINE - 1U);
      print("LOG.TXT   : line added, size %lu bytes\r\n", (uint32_t)f_size(&USERFile));
    }
    FRESULT close_res = f_close(&USERFile);
    if (res == FR_OK) res = close_res;
  }
  if (res != FR_OK) print("LOG.TXT   : write failed (%d)\r\n", res);
}

void sd_app_run(void)
{
  print("\r\n--- L073 SD logger ---\r\n");
  if (sd_init() != 0) {
    print("SD card not detected. Check wiring, power and the card.\r\n");
    return;
  }
  print_card();
  print_volume();
  if (sd_info.fs_type != 0) append_log();
  print("Done.\r\n");
}

#define BENCH_FILE   "BENCH.BIN"
#define BENCH_CHUNK  4096U
#define BENCH_CHUNKS 64U                       /* 256 KB */
#define BENCH_KB     (BENCH_CHUNK * BENCH_CHUNKS / 1024U)

static uint8_t bench_buf[BENCH_CHUNK];

static uint32_t kbps(uint32_t ms)
{
  return BENCH_KB * 1000U / (ms ? ms : 1U);
}

/* Writes at 4 MHz only: CRC is off, so a bad write at a higher clock could
 * damage the card contents unnoticed. Reads are tried at higher clocks too. */
void sd_app_benchmark(sd_bench_t *result)
{
  static const struct { uint32_t prescaler; const char *name; } clocks[] = {
    { SPI_BAUDRATEPRESCALER_8, "read  4 MHz" },
    { SPI_BAUDRATEPRESCALER_4, "read  8 MHz" },
    { SPI_BAUDRATEPRESCALER_2, "read 16 MHz" },
  };
  UINT done;
  uint32_t start;
  FRESULT res;

  memset(result, 0, sizeof *result);
  if (sd_info.fs_type == 0) return;

  res = f_open(&USERFile, BENCH_FILE, FA_CREATE_NEW | FA_WRITE);
  if (res != FR_OK) {
    print("Benchmark: cannot create " BENCH_FILE " (%d)\r\n", res);
    return;
  }
  for (uint32_t i = 0; i < BENCH_CHUNK; i++) bench_buf[i] = (uint8_t)(i * 7U + (i >> 8));

  start = HAL_GetTick();
  for (uint32_t n = 0; n < BENCH_CHUNKS && res == FR_OK; n++) {
    res = f_write(&USERFile, bench_buf, BENCH_CHUNK, &done);
    if (res == FR_OK && done != BENCH_CHUNK) res = FR_DENIED;
  }
  if (res == FR_OK) res = f_sync(&USERFile);
  if (res == FR_OK) {
    result->write_kbps = kbps(HAL_GetTick() - start);
    print("write 4 MHz: %lu KB in %lu ms = %lu KB/s\r\n", BENCH_KB, HAL_GetTick() - start, result->write_kbps);
  }
  f_close(&USERFile);

  for (uint32_t c = 0; c < 3U && res == FR_OK; c++) {
    uint32_t bad = 0, ms = 0;
    FRESULT read_res = f_open(&USERFile, BENCH_FILE, FA_READ);
    if (read_res != FR_OK) break;
    sd_set_clock(clocks[c].prescaler);
    for (uint32_t n = 0; n < BENCH_CHUNKS && read_res == FR_OK; n++) {
      start = HAL_GetTick();
      read_res = f_read(&USERFile, bench_buf, BENCH_CHUNK, &done);
      ms += HAL_GetTick() - start;             /* verification is not timed */
      for (uint32_t i = 0; i < BENCH_CHUNK; i++) {
        if (bench_buf[i] != (uint8_t)(i * 7U + (i >> 8))) bad++;
      }
    }
    sd_set_clock(SPI_BAUDRATEPRESCALER_8);
    f_close(&USERFile);
    if (read_res == FR_OK && bad == 0) {
      result->read_kbps[c] = kbps(ms);
      print("%s: %lu KB in %lu ms = %lu KB/s\r\n", clocks[c].name, BENCH_KB, ms, result->read_kbps[c]);
    } else {
      print("%s: FAILED (result %d, %lu bad bytes)\r\n", clocks[c].name, read_res, bad);
    }
  }
  if (res != FR_OK) print("Benchmark: write failed (%d)\r\n", res);
  print("Benchmark file removed: %s\r\n", f_unlink(BENCH_FILE) == FR_OK ? "yes" : "NO");
  result->ok = (res == FR_OK);
}

uint8_t sd_app_list(sd_entry_t *entries, uint8_t max, uint16_t *total)
{
  DIR dir;
  FILINFO info;
  uint8_t stored = 0;

  *total = 0;
  if (sd_info.fs_type == 0 || f_opendir(&dir, USERPath) != FR_OK) return 0;
  while (f_readdir(&dir, &info) == FR_OK && info.fname[0] != 0) {
    (*total)++;
    if (stored < max) {
      strncpy(entries[stored].name, info.fname, sizeof entries[stored].name - 1U);
      entries[stored].name[sizeof entries[stored].name - 1U] = 0;
      entries[stored].dir = (info.fattrib & AM_DIR) != 0;
      entries[stored].size = info.fsize;
      stored++;
    }
  }
  return stored;
}

void sd_app_print_files(void)
{
  sd_entry_t entries[12];
  uint16_t total;
  uint8_t n = sd_app_list(entries, 12, &total);

  print("Root directory: %u entries\r\n", total);
  for (uint8_t i = 0; i < n; i++) print("  %-12s %s %lu\r\n", entries[i].name, entries[i].dir ? "<DIR>" : "     ", entries[i].size);
}
