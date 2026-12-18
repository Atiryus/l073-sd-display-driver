#ifndef RTOS_APP_H
#define RTOS_APP_H

/* Creates the tasks and starts the scheduler. Does not return.
 * Call after the peripherals and the boot screen are ready. */
void rtos_start(void);

/* The SD card and FatFs (one shared FIL) are used by two tasks: take this
 * mutex around every group of f_* calls. */
void rtos_sd_lock(void);
void rtos_sd_unlock(void);

#endif
