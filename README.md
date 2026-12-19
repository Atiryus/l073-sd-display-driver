# l073-sd-display-driver: STM32L073 SD card driver, FatFs and ST7789 display demo

An SD card driver written from scratch for the **STM32L073RZ** (NUCLEO-L073RZ), talking to the
card in SPI mode, with FatFs on top and a 240x240 ST7789 display. The card driver is the main part; the
display shows its status and runs a few animations. Written in C on STM32 HAL, tested on hardware.

![The test setup: Nucleo, SD card module, ST7789 display, XH-A232 amplifier with a speaker, PC power supply](docs/test-setup.jpg)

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
- **WAV playback** through the DAC (PA4): PCM 8 or 16 bit, mono or stereo, read from the card (see [Audio](#audio))
- **FreeRTOS** (V10.2.0): four tasks, a queue from the serial interrupt and a mutex on the card
  (see [RTOS structure](#rtos-structure))

## Speed

Measured on the board with a 1 GB SDSC card (FAT16): a 256 KB file written and read back through FatFs,
every byte verified. Build configuration: Debug (`-O0`), only the SPI transfer loop is compiled with `-O2`.

| | First version (CMD17/CMD24, HAL) | Multi-block, HAL | Multi-block, register loop | Multi-block, DMA |
| --- | --- | --- | --- | --- |
| Write, 4 MHz | 90 KB/s | 208 KB/s | 175-210 KB/s | 266 KB/s |
| Read, 4 MHz | 83 KB/s | 90 KB/s | 232 KB/s | 439 KB/s |
| Read, 8 MHz | 116 KB/s | 129 KB/s | 294 KB/s | 805 KB/s |
| Read, 16 MHz | 116 KB/s | 130 KB/s | 340 KB/s | 1398 KB/s |

What the measurements showed:

- Going from 8 to 16 MHz changed nothing in the first two versions, so the SPI clock was not the limit:
  the cost was the HAL call per byte and a command per 512-byte block.
- Multiple-block commands (CMD18 / CMD25 with ACMD23 pre-erase) roughly doubled the write speed.
- The register loop removed the per-byte overhead and made reads 2.9 times faster than the first version.
- Write speed varies by about 20 % between runs, depending on where the card places the file.
- DMA for the 512-byte blocks (SPI1 on DMA1 channels 2 and 3) made 16 MHz reads 4.1 times faster than the register loop, close to the 2 MB/s raw SPI limit. Writes gained only 25 %: they are limited by the card's programming time. Since then the task sleeps on a semaphore while a block comes in and the DMA interrupt wakes it, so the display keeps drawing during a transfer: with the orbit page the display ran at 68 % of its idle rate during the benchmark, against 22 % with polling. The price is some interrupt overhead (16 MHz reads 1261 -> 1071 KB/s).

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
| Audio out | PA4 (A2) | DAC channel 1, to an amplifier input through a 1-10 uF capacitor |
| Page button | PC13 (B1) | polled every 5 ms by the input task, 40 ms debounce, long press 0.8 s, double click 0.3 s |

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
| `g` / `j` | game on / off (long press) and jump (click), for testing without the button |
| `b` | run the SD speed test |
| `l` | list the files in the card root |
| `d` | write `DEMO.BMP`, a test picture |
| `s` | free heap, the unused stack of each task and the DAC output value, late audio refills, display steps drawn, game frame statistics |
| `p` | play the next `.WAV` file in the card root |
| `x` | stop playing |
| `+` / `-` | volume up / down by 2 points (starts at 4 %; with a TPA3110 board even 10 % is loud) |

## Game frame rate

While the game runs, the bottom of the screen shows the frames per second and the **1 % low** (the frame rate of the
slowest 1 % of the frames, from the 99th percentile frame time). The `s` command adds the worst frame and how long one
frame takes to draw. Frames are timed from start to start, in whole milliseconds, with a histogram of 64 buckets.
The game is capped at one frame per 30 ms, so 33 fps is the ceiling.

| Situation | fps | 1 % low | Notes |
|---|---|---|---|
| game alone | 33 | 32 | a frame takes 2-5 ms to draw, so there is a lot of headroom |
| game during the SD benchmark | 31-33 | 15-24 | one hitch of about 180 ms when the benchmark starts |
| game while a 48 kHz WAV plays | 18-23 | 15 | the audio task and its polled SD reads take about half of the CPU |

- The crash screen draws three lines of text and takes about 180 ms, which shows up as the worst frame of a round.
- The overlay only redraws a number when it changes (6 ms once a second); the first version redrew all the text and
  cost 72 ms a frame. The interval after an overlay update is left out of the statistics.
- Playing audio costs the game most because the DAC needs DMA channel 2, so the SD card falls back to polled
  transfers while a file plays. Moving the SD card to another DMA channel is the way to give the CPU back.
## RTOS structure

The main loop of the first version (`lcd_poll`: button, serial, animation and SD in one function) is split
into FreeRTOS tasks. `main()` still brings up the hardware and the boot screen, then `rtos_start()` takes over.

| Task | Priority | Job |
| --- | --- | --- |
| `input` | 3 | reads B1 every 5 ms; turns clicks, double clicks and long presses into events |
| `serial` | 2 | runs the serial commands; waits on a queue filled by the USART2 interrupt |
| `audio` | 3 | refills the sound buffer from the card while a file plays; sleeps otherwise |
| `display` | 1 | waits for an event or for the next animation step, draws pages and the game |

- **Queues**: `input` and `serial` send events to `display`; the USART2 receive interrupt sends bytes to `serial`
  (`xQueueSendFromISR`), so no task polls the UART.
- **Mutex**: `display` (notes, photos) and `serial` (speed test, file list, `DEMO.BMP`) share one FatFs volume
  and one `FIL`. Each group of `f_*` calls runs between `rtos_sd_lock()` and `rtos_sd_unlock()`. FatFs itself
  is not built re-entrant.
- **Priorities**: `serial` runs above `display` on purpose, so the speed test is not slowed down by the
  animation (the numbers in [Speed](#speed) stay the same). The display freezes while the test runs, as before.
- **Tick**: one SysTick at 1 kHz serves both the HAL tick and the kernel (`SysTick_Handler` calls both).
- **Memory** (20 KB RAM): a 4.75 KB `heap_4` heap holds the task stacks, queues and mutex; about 190 bytes are left.
  A stack overflow check is on; `s` shows how much of each stack was never used.

## Audio

TIM6 sets the sample rate (the file's own rate), DMA moves a 2 x 256 sample double buffer into the DAC and the
`audio` task converts the next part of the file while the other half plays. Stereo is mixed to mono, 8 bit unsigned
and 16 bit signed samples become 12 bit. Checked on the card's four files (48 kHz 8 bit stereo, 32 kHz 8 bit stereo,
44.1 kHz 16 bit mono): the DAC output follows the samples, and it plays through an XH-A232 amplifier and a small
speaker. There is a faint background crackle while it plays; the amplifier is a cheap board, the supply is an old PC
power supply and the wiring is loose jumper wires, so this is expected. The buffer refill is never late (the `s`
command counts late refills: 0 over 25 s at 48 kHz with the display animating).

- The DAC request is only wired to DMA1 channel 2, which the SD driver uses for SPI1 receive. While a file plays the
  driver falls back to polled transfers (about 230 KB/s, the sound needs at most 96 KB/s) and returns to DMA afterwards.
- The DAC is switched off when a file ends. A DAC that stays on drives PA4 and passes supply and display noise to the
  amplifier as a constant crackle; with the DAC off the pin floats and the amplifier is silent.
- The SD card is busy for a moment when a photo is drawn; the sound can drop out then.
- Wiring for an amplifier: PA4 to a capacitor (1-10 uF, plus side to PA4) to the amplifier input, ground to ground.
  A class D board such as the XH-A232 (TPA3110, 8-26 V) needs its own supply, not the Nucleo's.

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
Core/Src/rtos_app.c    tasks (input, serial, display), queues, SD mutex
Core/Inc/FreeRTOSConfig.h    kernel configuration
Middlewares/Third_Party/FreeRTOS   kernel sources (V10.2.0, Cortex-M0 port, heap_4)
Core/Src/audio.c       WAV playback: DAC, TIM6, DMA, audio task
Core/Src/lcd_app.c     page handling: events in, animation steps out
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
- Reads at 16 MHz depend on the jumper wires: they ran at 1213-1398 KB/s, then failed (bad bytes, on the same code) until a wire was reseated. 8 MHz (about 770-805 KB/s) never failed.
- No card-detect pin handling, no long file names, blocks go by DMA and the task sleeps meanwhile. Before the scheduler starts (card initialisation) and while a file plays, transfers are polled.
- The date of files is not set (no RTC time source).
- FreeRTOS was added by hand: `l073-sd-logger.ioc` does not know about it. Regenerating code from CubeMX would
  bring back the empty `SVC_Handler` / `PendSV_Handler` in `stm32l0xx_it.c`; delete them again.
