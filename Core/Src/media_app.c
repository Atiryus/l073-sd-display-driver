#include <string.h>
#include "fatfs.h"
#include "st7789.h"
#include "sd_app.h"
#include "media_app.h"

#define NOTES_FILE "NOTLAR.TXT"
#define NOTE_MAX   120U

/* ---- notes ------------------------------------------------------------- */

static void create_sample_notes(void)
{
  static const char text[] =
    "Bu bir ornek nottur.\r\n"
    "NOTLAR.TXT dosyasini bilgisayarda ac, her satira bir not yaz.\r\n"
    "Notlar ekranda birkac saniyede bir degisir.\r\n";
  UINT written;

  if (f_open(&USERFile, NOTES_FILE, FA_CREATE_NEW | FA_WRITE) == FR_OK) {
    f_write(&USERFile, text, sizeof text - 1U, &written);
    f_close(&USERFile);
  }
}

uint16_t media_read_note(uint16_t index, char *out, uint16_t max)
{
  char line[NOTE_MAX];
  uint16_t count = 0;

  out[0] = 0;
  if (sd_info.fs_type == 0) return 0;
  if (f_stat(NOTES_FILE, NULL) != FR_OK) create_sample_notes();

  for (int pass = 0; pass < 2; pass++) {
    uint16_t wanted = (pass == 0) ? 0xFFFFU : (uint16_t)(index % count);
    uint16_t n = 0;

    if (f_open(&USERFile, NOTES_FILE, FA_READ) != FR_OK) return 0;
    while (f_gets(line, sizeof line, &USERFile) != NULL) {
      size_t len = strlen(line);
      while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
      if (len == 0) continue;
      if (pass == 1 && n == wanted) {
        strncpy(out, line, max - 1U);
        out[max - 1U] = 0;
        break;
      }
      n++;
    }
    f_close(&USERFile);
    if (pass == 0) {
      count = n;
      if (count == 0) return 0;
    }
  }
  return count;
}

/* ---- BMP pictures ------------------------------------------------------ */

static int is_bmp(const FILINFO *info)
{
  size_t n = strlen(info->fname);
  if (info->fattrib & (AM_DIR | AM_HID | AM_SYS)) return 0;
  return n > 4U && strcmp(info->fname + n - 4U, ".BMP") == 0;
}

/* Finds BMP number `index`; returns how many BMP files there are. */
static uint8_t find_bmp(uint8_t index, FILINFO *found)
{
  DIR dir;
  FILINFO info;
  uint8_t n = 0;

  if (f_opendir(&dir, USERPath) != FR_OK) return 0;
  while (f_readdir(&dir, &info) == FR_OK && info.fname[0] != 0) {
    if (!is_bmp(&info)) continue;
    if (n == index) *found = info;
    if (n < 255U) n++;
  }
  f_closedir(&dir);
  return n;
}

static uint32_t le32(const uint8_t *p)
{
  return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int media_show_bmp(uint8_t index, uint8_t *count)
{
  static uint8_t src[720], dst[480];
  FILINFO info;
  uint8_t hdr[54];
  UINT br;
  int32_t w, h;
  uint32_t offset, stride;
  uint8_t top_down;
  uint8_t n;

  *count = 0;
  if (sd_info.fs_type == 0) return -1;
  n = find_bmp(0xFF, &info);        /* counts only: no picture has index 255 */
  *count = n;
  if (n == 0) return 1;
  find_bmp(index % n, &info);

  if (f_open(&USERFile, info.fname, FA_READ) != FR_OK) return -2;
  if (f_read(&USERFile, hdr, sizeof hdr, &br) != FR_OK || br != sizeof hdr || hdr[0] != 'B' || hdr[1] != 'M') {
    f_close(&USERFile);
    return -3;
  }
  offset = le32(hdr + 10);
  w = (int32_t)le32(hdr + 18);
  h = (int32_t)le32(hdr + 22);
  top_down = (h < 0);
  if (top_down) h = -h;
  if (hdr[28] != 24 || le32(hdr + 30) != 0 || w <= 0 || w > (int32_t)LCD_WIDTH || h <= 0 || h > (int32_t)LCD_HEIGHT) {
    f_close(&USERFile);
    return -4;
  }
  stride = ((uint32_t)w * 3U + 3U) & ~3U;

  if (w < (int32_t)LCD_WIDTH || h < (int32_t)LCD_HEIGHT) st7789_fill_rect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BLACK);
  st7789_begin_pixels((LCD_WIDTH - w) / 2U, (LCD_HEIGHT - h) / 2U, w, h);
  for (int32_t y = 0; y < h; y++) {
    int32_t file_row = top_down ? y : (h - 1 - y);   /* BMP rows are usually stored bottom-up */
    if (f_lseek(&USERFile, offset + (uint32_t)file_row * stride) != FR_OK ||
        f_read(&USERFile, src, (UINT)w * 3U, &br) != FR_OK || br != (UINT)w * 3U) {
      f_close(&USERFile);
      return -5;
    }
    for (int32_t x = 0; x < w; x++) {
      uint8_t b = src[3 * x], g = src[3 * x + 1], r = src[3 * x + 2];
      uint16_t c = RGB565(r, g, b);
      dst[2 * x] = c >> 8;
      dst[2 * x + 1] = c;
    }
    st7789_write_pixels(dst, (uint16_t)(2 * w));
  }
  f_close(&USERFile);
  return 0;
}

int media_make_demo_bmp(void)
{
  static uint8_t row[720];
  uint8_t hdr[54] = { 'B', 'M' };
  UINT done;
  uint32_t size = 54U + 240U * 720U;

  hdr[2] = size; hdr[3] = size >> 8; hdr[4] = size >> 16;
  hdr[10] = 54; hdr[14] = 40; hdr[18] = 240; hdr[22] = 240; hdr[26] = 1; hdr[28] = 24;
  if (f_open(&USERFile, "DEMO.BMP", FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) return -1;
  f_write(&USERFile, hdr, sizeof hdr, &done);
  for (int file_row = 0; file_row < 240; file_row++) {
    int y = 239 - file_row;                         /* picture row, 0 = top */
    for (int x = 0; x < 240; x++) {
      uint8_t r = x, g = y, b = 255 - x;            /* colour gradient */
      if (x < 30 && y < 30) { r = 255; g = 0; b = 0; }          /* top left: red */
      if (x >= 210 && y >= 210) { r = 0; g = 0; b = 255; }      /* bottom right: blue */
      row[3 * x] = b; row[3 * x + 1] = g; row[3 * x + 2] = r;
    }
    f_write(&USERFile, row, sizeof row, &done);
  }
  return (f_close(&USERFile) == FR_OK) ? 0 : -2;
}
