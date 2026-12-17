/* Abstract animations for the ST7789 display. Each effect has an enter function
 * (draws the static part, resets the state) and a step function (one frame). */
#ifndef VISUALS_H
#define VISUALS_H

void vis_init(void);

void vis_plasma_enter(void);
void vis_plasma_step(void);
void vis_orbit_enter(void);
void vis_orbit_step(void);
void vis_stars_enter(void);
void vis_stars_step(void);
void vis_matrix_enter(void);
void vis_matrix_step(void);

#endif
