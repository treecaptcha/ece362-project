#ifndef SCREEN_UI_H
#define SCREEN_UI_H

#include <stdbool.h>
#include <stdint.h>

/* Knob positions from the project doc */
typedef enum {
    SCREEN_MODE_OFF = 0,     /* knob 0 */
    SCREEN_MODE_VOLTMETER,   /* knob 1 */
    SCREEN_MODE_AMMETER,     /* knob 2 */
    SCREEN_MODE_RESISTOR,    /* knob 3 */
    SCREEN_MODE_CAPACITOR,   /* knob 4 */
    SCREEN_MODE_UNKNOWN,     /* knob 5 */
    SCREEN_MODE_VISA,        /* knob 6 */
    SCREEN_MODE_AD2,         /* knob 7 */
} screen_mode_t;

/* Init SPI + ST7735, clears screen, backlight on. */
void screen_init(void);

/* Switch mode: redraws header/static layout. */
void screen_set_mode(screen_mode_t mode);

/* Map raw knob position (0-7) to a mode. */
screen_mode_t screen_mode_from_knob(uint8_t knob_pos);

/* Show a reading in BASE units (V, A, ohm, F). Auto-selects prefix
 * (p n u m - k M) and decimals. Only redraws the value area (no flicker).
 * Ignored in non-measurement modes. */
void screen_show_value(double base_value);

/* Show "OL" (over-limit / open circuit) in current mode's base unit. */
void screen_show_overload(void);

void screen_set_backlight(bool on);

#endif /* SCREEN_UI_H */