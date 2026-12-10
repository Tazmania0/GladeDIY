#ifndef GL_BATTERY_H
#define GL_BATTERY_H
#include <stdint.h>
#include <stdbool.h>
bool gl_battery_usb_powered(void);
/* Raw, uncalibrated MCU VDD in mV; returns a negative errno on failure.
 * Thread context only. The battery percentage curve is a separate core model. */
int gl_battery_read(uint16_t *millivolts);
#endif
