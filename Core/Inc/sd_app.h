#ifndef SD_APP_H
#define SD_APP_H

#include <stdint.h>

typedef struct {
  uint8_t  detected;      /* card answered */
  uint8_t  sdhc;          /* 1 = SDHC/SDXC, 0 = SDSC */
  uint32_t capacity_mb;
  uint8_t  fs_type;       /* 0 = none, 1 = FAT12, 2 = FAT16, 3 = FAT32 */
  uint32_t total_mb;
  uint32_t free_mb;
  uint32_t boot_count;    /* lines in LOG.TXT */
} sd_info_t;

typedef struct {
  uint8_t  ok;            /* 1 when the test ran */
  uint32_t write_kbps;    /* 4 MHz */
  uint32_t read_kbps[3];  /* 4, 8 and 16 MHz; 0 = failed */
} sd_bench_t;

typedef struct {
  char     name[13];
  uint8_t  dir;
  uint32_t size;
} sd_entry_t;

extern sd_info_t sd_info;

/* Prints card information over USART2 and appends a line to LOG.TXT */
void sd_app_run(void);

/* Writes 256 KB at 4 MHz, reads it back at 4, 8 and 16 MHz, removes the file */
void sd_app_benchmark(sd_bench_t *result);

/* Lists the root directory. Returns the number of entries stored (at most max);
 * *total gets the real number of entries. */
uint8_t sd_app_list(sd_entry_t *entries, uint8_t max, uint16_t *total);

/* Prints the root directory on the serial port */
void sd_app_print_files(void);

#endif
