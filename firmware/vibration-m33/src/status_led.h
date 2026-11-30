#ifndef STATUS_LED_H
#define STATUS_LED_H

#include <stdbool.h>

/* LD3 as the app's status light: blinks while all is well, steady on when something failed. */

/* Check the GPIO driver and set the pin as an output, starting off. false if that fails. */
bool status_led_init(void);

void status_led_on(void);
void status_led_toggle(void);

#endif
