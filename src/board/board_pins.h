#ifndef GLADE_BOARD_PINS_H
#define GLADE_BOARD_PINS_H
#include <zephyr/drivers/gpio.h>
/* Wiring defaults live in glade-pins.h and are resolved through app.overlay. */
#define OEM_TRIGGER_NODE DT_NODELABEL(gl_trigger)
#define MANUAL_BUTTON_NODE DT_NODELABEL(gl_button)
#define STATUS_LED_NODE DT_NODELABEL(led0)
typedef void (*gl_input_cb)(bool level, int64_t ms);
/* Callback receives logical pressed state after board debounce, in workqueue
 * context. It must enqueue work rather than block on application processing. */
int gl_board_init(gl_input_cb cb);
/* false sinks LOW; true releases the OEM pull-up. */
int gl_board_trigger(bool released);
/* Local nRF GPIO only: safe under the actuator's spinlock. outputs uses bit 0
 * for OEM release/MX IN1 and bit 1 for MX IN2; zero always requests safe-off.
 * motor() is called from timer ISR; prepare() is used at boot/start in a thread. */
int gl_board_motor_prepare(void);
int gl_board_motor(uint8_t outputs);
int gl_board_button(void);
void gl_board_status(bool powered);
#endif
