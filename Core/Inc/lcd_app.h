#ifndef LCD_APP_H
#define LCD_APP_H

/* Boot screen: call first, before the slow SD start-up */
void lcd_splash(void);

/* Waits out the minimum splash time, then shows page 1 */
void lcd_start(void);

/* Call from the main loop: B1 (or 'n' over the serial port) switches page,
 * 'b' runs the SD speed test (result on the serial port), 'd' writes DEMO.BMP, 'l' lists the files. */
void lcd_poll(void);

#endif
