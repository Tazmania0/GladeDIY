#ifndef GLADE_PINS_H
#define GLADE_PINS_H

/* Build-time wiring: nRF port/pin numbers, not XIAO D/A pad numbers.
 * Edit these defaults for your wiring. DTS_EXTRA_CPPFLAGS may override them.
 */
#ifndef GLADE_TRIGGER_PORT
#define GLADE_TRIGGER_PORT 0
#endif
#ifndef GLADE_TRIGGER_PIN
#define GLADE_TRIGGER_PIN 2
#endif
#ifndef GLADE_BUTTON_PORT
#define GLADE_BUTTON_PORT 0
#endif
#ifndef GLADE_BUTTON_PIN
#define GLADE_BUTTON_PIN 3
#endif

/* IN1 shares the configurable trigger pin; IN2 is only used by MX1508. */
#ifndef GLADE_MOTOR_IN2_PORT
#define GLADE_MOTOR_IN2_PORT GLADE_TRIGGER_PORT
#endif
#ifndef GLADE_MOTOR_IN2_PIN
#define GLADE_MOTOR_IN2_PIN 28
#endif

#if GLADE_TRIGGER_PORT < 0 || GLADE_TRIGGER_PORT > 1 || \
    GLADE_BUTTON_PORT < 0 || GLADE_BUTTON_PORT > 1
#error "Glade GPIO ports must be 0 or 1"
#endif
#if GLADE_TRIGGER_PIN < 0 || GLADE_TRIGGER_PIN > 31 || \
    (GLADE_TRIGGER_PORT == 1 && GLADE_TRIGGER_PIN > 15) || \
    GLADE_BUTTON_PIN < 0 || GLADE_BUTTON_PIN > 31 || \
    (GLADE_BUTTON_PORT == 1 && GLADE_BUTTON_PIN > 15)
#error "Glade GPIO pins must be P0.00-P0.31 or P1.00-P1.15"
#endif
#if GLADE_TRIGGER_PORT == GLADE_BUTTON_PORT && GLADE_TRIGGER_PIN == GLADE_BUTTON_PIN
#error "Glade trigger and button must use different GPIOs"
#endif

#if GLADE_TRIGGER_PORT == 0
#define GLADE_TRIGGER_GPIO gpio0
#else
#define GLADE_TRIGGER_GPIO gpio1
#endif
#if GLADE_BUTTON_PORT == 0
#define GLADE_BUTTON_GPIO gpio0
#else
#define GLADE_BUTTON_GPIO gpio1
#endif

#endif

/* Re-evaluate when the backend overlay follows app.overlay. */
/* These checks intentionally sit outside the include guard: app.overlay reads
 * the pin defaults before mx1508.overlay defines GLADE_MX1508_WIRING. */
#if defined(GLADE_MX1508_WIRING)
#if GLADE_MOTOR_IN2_PORT != GLADE_TRIGGER_PORT
#error "MX1508 inputs must share one GPIO port"
#endif
#if GLADE_MOTOR_IN2_PIN < 0 || GLADE_MOTOR_IN2_PIN > 31 || \
    (GLADE_MOTOR_IN2_PORT == 1 && GLADE_MOTOR_IN2_PIN > 15)
#error "Invalid MX1508 IN2 pin"
#endif
#if GLADE_MOTOR_IN2_PIN == GLADE_TRIGGER_PIN || \
    (GLADE_MOTOR_IN2_PORT == GLADE_BUTTON_PORT && GLADE_MOTOR_IN2_PIN == GLADE_BUTTON_PIN)
#error "MX1508 inputs and button must use different GPIOs"
#endif
#endif
