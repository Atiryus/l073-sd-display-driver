#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "sd_app.h"
#include "media_app.h"
#include "lcd_app.h"
#include "audio.h"
#include "rtos_app.h"

extern UART_HandleTypeDef huart2;

/* Priorities: the button must never miss an edge, the serial commands (SD benchmark)
 * run ahead of the display so the speed test is not slowed down by the animation. */
#define PRIO_DISPLAY  1
#define PRIO_SERIAL   2
#define PRIO_INPUT    3

#define DEBOUNCE_MS   40U
#define LONG_MS       800U      /* hold B1 this long: game on / off */
#define DOUBLE_MS     300U      /* two clicks within this time: previous page */

static QueueHandle_t event_queue;       /* input / serial task -> display task */
static QueueHandle_t key_queue;         /* USART2 interrupt -> serial task */
static SemaphoreHandle_t sd_mutex;
static TaskHandle_t display_handle, serial_handle, input_handle;
static uint8_t rx_byte;

/* Before rtos_start() there is only one thread of execution and no mutex yet. */
void rtos_sd_lock(void)   { if (sd_mutex) xSemaphoreTake(sd_mutex, portMAX_DELAY); }
void rtos_sd_unlock(void) { if (sd_mutex) xSemaphoreGive(sd_mutex); }

static void post(lcd_event_t event)
{
  uint8_t value = (uint8_t)event;
  xQueueSend(event_queue, &value, 0);     /* a full queue drops the event */
}

static void print(const char *fmt, ...)
{
  char line[96];
  va_list args;

  va_start(args, fmt);
  vsnprintf(line, sizeof line, fmt, args);
  va_end(args);
  HAL_UART_Transmit(&huart2, (uint8_t *)line, strlen(line), 200);
}

/* ---- USART2 receive: interrupt -> queue ------------------------------------ */

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
  BaseType_t woken = pdFALSE;

  if (huart != &huart2) return;
  xQueueSendFromISR(key_queue, &rx_byte, &woken);
  HAL_UART_Receive_IT(&huart2, &rx_byte, 1);
  portYIELD_FROM_ISR(woken);
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
  if (huart == &huart2) HAL_UART_Receive_IT(&huart2, &rx_byte, 1);   /* e.g. overrun: keep listening */
}

/* ---- tasks ----------------------------------------------------------------- */

/* B1: debounce, click / double click / long press -> events for the display. */
static void input_task(void *arg)
{
  uint8_t was_pressed = 0, consumed = 0, click_pending = 0;
  uint32_t changed_ms = 0, press_ms = 0, click_ms = 0;

  (void)arg;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(5));
    uint32_t now = xTaskGetTickCount();
    uint8_t pressed = (HAL_GPIO_ReadPin(B1_GPIO_Port, B1_Pin) == GPIO_PIN_RESET);

    if (pressed != was_pressed && now - changed_ms >= DEBOUNCE_MS) {
      was_pressed = pressed;
      changed_ms = now;
      if (pressed) {
        press_ms = now;
        consumed = 0;
        post(LCD_EV_PRESS);
        if (!lcd_in_game() && click_pending) {          /* double click */
          click_pending = 0;
          consumed = 1;
          post(LCD_EV_PREV);
        }
      } else if (!consumed && !lcd_in_game()) {
        click_pending = 1;                              /* wait: it may become a double click */
        click_ms = now;
      }
    }
    if (pressed && !consumed && now - press_ms >= LONG_MS) {
      consumed = 1;
      click_pending = 0;
      post(LCD_EV_GAME);
    }
    if (click_pending && now - click_ms >= DOUBLE_MS) {
      click_pending = 0;
      post(LCD_EV_NEXT);
    }
  }
}

/* Drawing and animation: wakes for events, or when the page wants its next step. */
static void display_task(void *arg)
{
  uint8_t value;

  (void)arg;
  for (;;) {
    uint32_t wait_ms = lcd_step();
    if (xQueueReceive(event_queue, &value, pdMS_TO_TICKS(wait_ms)) == pdPASS) lcd_event((lcd_event_t)value);
  }
}

static void print_stats(void)
{
  static const struct { const char *name; TaskHandle_t *handle; } tasks[] = {
    { "input",   &input_handle },
    { "serial",  &serial_handle },
    { "display", &display_handle },
    { "audio",   &audio_handle },
  };

  print("Free heap %u bytes (lowest %u)\r\n", (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize());
  for (uint8_t i = 0; i < sizeof tasks / sizeof tasks[0]; i++) {
    print("  %-8s stack never used: %u words\r\n", tasks[i].name, (unsigned)uxTaskGetStackHighWaterMark(*tasks[i].handle));
  }
  print("DAC output now: %u (2048 = silence), late refills: %lu\r\n", (unsigned)audio_dac_value(), (unsigned long)audio_underruns);
  print("Display steps drawn: %lu\r\n", (unsigned long)lcd_steps);
  {
    uint32_t fps, low, worst, wavg, wmax;
    lcd_perf(&fps, &low, &worst, &wavg, &wmax);
    print("Game: %lu fps, 1%% low %lu fps, worst frame %lu ms, draw time avg %lu / max %lu ms, fps text %lu ms\r\n",
          (unsigned long)fps, (unsigned long)low, (unsigned long)worst, (unsigned long)wavg, (unsigned long)wmax, (unsigned long)lcd_perf_overlay_ms());
  }
}

/* Serial commands: n next page, b SD benchmark, d write DEMO.BMP, l list files, s task statistics. */
static void serial_task(void *arg)
{
  uint8_t key, wav_index = 0;

  (void)arg;
  for (;;) {
    xQueueReceive(key_queue, &key, portMAX_DELAY);
    if (key == 'n') {
      post(LCD_EV_NEXT);
    } else if (key == 'g') {
      post(LCD_EV_GAME);                      /* game on / off, same as a long press */
    } else if (key == 'j') {
      post(LCD_EV_PRESS);                     /* jump */
    } else if (key == 'b') {
      sd_bench_t result;
      rtos_sd_lock();
      sd_app_benchmark(&result);              /* the result goes to the serial port */
      rtos_sd_unlock();
    } else if (key == 'd') {
      rtos_sd_lock();
      media_make_demo_bmp();
      rtos_sd_unlock();
    } else if (key == 'l') {
      rtos_sd_lock();
      sd_app_print_files();
      rtos_sd_unlock();
    } else if (key == 's') {
      print_stats();
    } else if (key == 'p') {
      audio_play(wav_index++);                /* next WAV file in the card root */
    } else if (key == 'x') {
      audio_stop();
    } else if (key == '+' || key == '-') {
      print("Volume %u %%\r\n", audio_volume_step(key == '+' ? 2 : -2));
    }
  }
}

/* ---- start ----------------------------------------------------------------- */

void rtos_start(void)
{
  event_queue = xQueueCreate(8, sizeof(uint8_t));
  key_queue = xQueueCreate(8, sizeof(uint8_t));
  sd_mutex = xSemaphoreCreateMutex();
  if (!event_queue || !key_queue || !sd_mutex ||
      xTaskCreate(input_task, "input", 80, NULL, PRIO_INPUT, &input_handle) != pdPASS ||
      xTaskCreate(serial_task, "serial", 288, NULL, PRIO_SERIAL, &serial_handle) != pdPASS ||
      xTaskCreate(display_task, "display", 288, NULL, PRIO_DISPLAY, &display_handle) != pdPASS) {
    Error_Handler();
  }

  audio_start();
  HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);
  HAL_NVIC_EnableIRQ(USART2_IRQn);
  HAL_UART_Receive_IT(&huart2, &rx_byte, 1);

  vTaskStartScheduler();
  Error_Handler();                            /* only reached if there is no memory for the idle task */
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
  (void)task;
  (void)name;
  Error_Handler();
}
