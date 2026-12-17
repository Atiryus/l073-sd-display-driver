# l073-sd-display-driver: STM32L073 SD card driver, FatFs and ST7789 display demo

An SD card driver written from scratch for the **STM32L073RZ** (NUCLEO-L073RZ), talking to the
card in SPI mode, with FatFs on top and a 240x240 ST7789 display. The card driver is the main part; the
display shows its status and runs a few animations. Written in C on STM32 HAL, tested on hardware.

## What it does

- **SD card over SPI**: identification (CMD0, CMD8, ACMD41, CMD58), capacity from the CSD register,
  single- and multiple-block read and write
- **FatFs (R0.11)** on the driver: mounts FAT16/FAT32, appends a line to `LOG.TXT` on every boot
- **Register-level SPI transfer loop** instead of per-byte HAL calls (see [Speed](#speed))
- **ST7789 driver** on its own SPI bus: no frame buffer (the 240x240x16 bit picture is 112 KB, the
  MCU has 20 KB RAM), pixels are streamed straight into the display
- **Display pages** (button B1 switches): plasma, orbiting dots, star field, falling characters,
  a beating heart, notes read from `NOTLAR.TXT`, and a photo slideshow from `.BMP` files on the card
- **Button controls** (B1): click = next page, double click = previous page, hold for 0.8 s = start or
  leave a one-button runner game (jump over the blocks, stay on the ground under the yellow flying ones)
- **Serial console** on the ST-Link virtual COM port (115200 baud): card info at boot, a speed test and
  a directory listing on request

## Speed

Measured on the board with a 1 GB SDSC card (FAT16): a 256 KB file written and read back through FatFs,
every byte verified. Build configuration: Debug (`-O0`), only the SPI transfer loop is compiled with `-O2`.

| | First version (CMD17/CMD24, HAL) | Multi-block, HAL | Multi-block, register loop |
| --- | --- | --- | --- |
| Write, 4 MHz | 90 KB/s | 208 KB/s | 175-210 KB/s |
| Read, 4 MHz | 83 KB/s | 90 KB/s | 232 KB/s |
| Read, 8 MHz | 116 KB/s | 129 KB/s | 294 KB/s |
| Read, 16 MHz | 116 KB/s | 130 KB/s | 340 KB/s |

What the measurements showed:

- Going from 8 to 16 MHz changed nothing in the first two versions, so the SPI clock was not the limit:
  the cost was the HAL call per byte and a command per 512-byte block.
- Multiple-block commands (CMD18 / CMD25 with ACMD23 pre-erase) roughly doubled the write speed.
- The register loop removed the per-byte overhead and made reads 2.9 times faster than the first version.
- Write speed varies by about 20 % between runs, depending on where the card places the file.
- The raw SPI limit at 16 MHz is 2 MB/s; the rest is command latency and FatFs overhead. DMA is the next step.

Writes were only tested at 4 MHz. In SPI mode the CRC is off, so a corrupted write at a higher clock would not
be noticed; reads were verified at 4, 8 and 16 MHz.

## Hardware

| Part | Notes |
| --- | --- |
| NUCLEO-L073RZ | 32 MHz from the HSI16 PLL |
| SD card module (SPI) | 3.3 V logic; modules with an onboard regulator take 5 V on VCC |
| 1.3" 240x240 IPS display, ST7789 | module without a CS pin, so it has its own SPI |

| Signal | Pin | Peripheral |
| --- | --- | --- |
| SD SCK / MISO / MOSI | PB3 / PA6 / PA7 | SPI1 (PA6 with pull-up) |
| SD CS | PB6 | GPIO |
| Display SCL / SDA | PB13 / PB15 | SPI2, mode 3, 16 MHz |
| Display RES / DC / BLK | PB1 / PB2 / PB0 | GPIO |
| Serial console | PA2 / PA3 | USART2 (ST-Link VCP) |
| Page button | PC13 (B1) | polled, 40 ms debounce, long press 0.8 s, double click 0.3 s |

## How the card is brought up

1. At 250 kHz (the identification limit is 400 kHz), CS high, 80 clocks.
2. `CMD0` with CS low puts the card in SPI mode; `CMD8` (`0x1AA`) tells a version 2 card from version 1.
3. `ACMD41` (with the HCS bit for version 2) until the card leaves idle; `CMD58` reads the OCR: the CCS bit
   tells SDHC (block addressing) from SDSC (byte addressing, `CMD16` fixes the block size to 512).
4. The clock goes up to 4 MHz, `CMD9` reads the CSD and the capacity follows from it.

`CMD12` (stop transmission) is the one command sent without toggling CS, as the card needs it inside the
running transfer.

## Serial console

Open the ST-Link virtual COM port at 115200 baud. At boot it prints the card type, capacity, volume
information and the `LOG.TXT` size. Single-character commands:

| Key | Action |
| --- | --- |
| `n` | next display page (same as B1) |
| `b` | run the SD speed test |
| `l` | list the files in the card root |
| `d` | write `DEMO.BMP`, a test picture |

## Photos and notes

- **Photos**: uncompressed 24 bit BMP files up to 240x240 in the card root. `tools/make_bmp.py`
  converts any picture (needs Pillow): `python tools/make_bmp.py a.jpg b.png -o E:\`
- **Notes**: one note per line in `NOTLAR.TXT` (created with a sample if missing). The font is ASCII only, so Turkish
  letters are shown as their plain versions.

## Repository layout

```
Core/Src/sd_spi.c      SD card driver (SPI1)
Core/Src/sd_app.c      card info, LOG.TXT, speed test, directory listing
FATFS/Target/user_diskio.c   glue between FatFs and the driver
Core/Src/st7789.c      display driver (SPI2), 5x7 font in font5x7.h
Core/Src/visuals.c     plasma, orbit, stars, falling characters
Core/Src/lcd_app.c     page handling and button (click, double click, long press)
Core/Src/game.c        the runner game
Core/Src/media_app.c   notes and BMP photos from the card
tools/make_bmp.py      picture converter
l073-sd-logger.ioc     STM32CubeMX configuration
```

## Building

Open the project in STM32CubeIDE (written with 2.3.0), build the Debug configuration and flash. The
`Debug/` folder is not in the repository.

## Limitations

- Only tested with an SDSC card (1 GB, FAT16). The SDHC/SDXC path is written but has not run on a real SDHC card.
- exFAT (the usual format of cards above 32 GB) is not supported; use FAT32.
- No card-detect pin handling, no long file names, SPI transfers are polled (no DMA yet).
- The date of files is not set (no RTC time source).
