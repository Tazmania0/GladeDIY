#include "board_pins.h"
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/device.h>
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(board, LOG_LEVEL_INF);
static const struct gpio_dt_spec trigger = GPIO_DT_SPEC_GET(OEM_TRIGGER_NODE, gpios);
#if defined(CONFIG_GLADE_MX1508)
static const struct gpio_dt_spec motor_in2 = GPIO_DT_SPEC_GET(DT_NODELABEL(gl_motor_in2), gpios);
BUILD_ASSERT(DT_SAME_NODE(DT_GPIO_CTLR(OEM_TRIGGER_NODE, gpios),
                         DT_GPIO_CTLR(DT_NODELABEL(gl_motor_in2), gpios)),
             "MX1508 inputs must share a GPIO port");
BUILD_ASSERT(DT_GPIO_PIN(OEM_TRIGGER_NODE, gpios) !=
             DT_GPIO_PIN(DT_NODELABEL(gl_motor_in2), gpios), "MX1508 inputs must differ");
BUILD_ASSERT(!(DT_SAME_NODE(DT_GPIO_CTLR(MANUAL_BUTTON_NODE, gpios),
                          DT_GPIO_CTLR(DT_NODELABEL(gl_motor_in2), gpios)) &&
               DT_GPIO_PIN(MANUAL_BUTTON_NODE, gpios) ==
               DT_GPIO_PIN(DT_NODELABEL(gl_motor_in2), gpios)), "IN2 conflicts with button");
#endif
static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(MANUAL_BUTTON_NODE, gpios);
static const struct gpio_dt_spec leds[] = {GPIO_DT_SPEC_GET(DT_NODELABEL(led0), gpios),
                                           GPIO_DT_SPEC_GET(DT_NODELABEL(led1), gpios),
                                           GPIO_DT_SPEC_GET(DT_NODELABEL(led2), gpios)};
static struct gpio_callback button_cb;
static gl_input_cb handler;
static int safe_boot(void) {
    /* Establish off levels before settings/stack setup can take time. External
     * input pull-downs are still required during reset and the UF2 bootloader. */
    int rc = gl_board_motor_prepare();
    for (unsigned i = 0; i < ARRAY_SIZE(leds); i++) {
        int err = gpio_pin_configure_dt(&leds[i], GPIO_OUTPUT_INACTIVE);
        if (!rc)
            rc = err;
    }
    return rc;
}
/* Run after GPIO drivers, before application/stack initialization. */
SYS_INIT(safe_boot, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);
static void button_debounced(struct k_work *work) {
    /* gpio_pin_get_dt() applies ACTIVE_LOW, so true means physically pressed.
     * Re-read after debounce instead of forwarding an obsolete interrupt edge. */
    ARG_UNUSED(work);
    int level = gpio_pin_get_dt(&button);
    if (handler && level >= 0)
        handler(level != 0, k_uptime_get());
}
K_WORK_DELAYABLE_DEFINE(button_work, button_debounced);
static void input_irq(const struct device *dev, struct gpio_callback *cb, uint32_t pins) {
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);
    /* Coalesce bouncing edges before they reach the controller queue. */
    (void)k_work_reschedule(&button_work, K_MSEC(20));
}
int gl_board_init(gl_input_cb cb) {
    handler = cb;
    /* Settings and ZBOSS use internal flash only. The NOR driver wakes the
       board's external flash at boot; suspend sends DPD, uninitializes QSPI
       and applies sleep pinctrl. Keep it suspended for this application. */
    const struct device *external_flash = DEVICE_DT_GET(DT_NODELABEL(p25q16h));
    int flash_rc = device_is_ready(external_flash)
                       ? pm_device_action_run(external_flash, PM_DEVICE_ACTION_SUSPEND)
                       : -ENODEV;
    if (flash_rc && flash_rc != -EALREADY)
        LOG_WRN("External flash power-down failed: %d", flash_rc);
    else
        LOG_INF("External flash suspended");
    if (!gpio_is_ready_dt(&button))
        return -ENODEV;
    int rc = gpio_pin_configure_dt(&button, GPIO_INPUT);
    gpio_init_callback(&button_cb, input_irq, BIT(button.pin));
    if (!rc)
        rc = gpio_add_callback(button.port, &button_cb);
    if (!rc)
        rc = gpio_pin_interrupt_configure_dt(&button, GPIO_INT_EDGE_BOTH);
    return rc;
}
int gl_board_trigger(bool released) { return gpio_pin_set_dt(&trigger, released); }
int gl_board_motor_prepare(void) {
    /* DT supplies open-drain for OEM and push-pull for MX1508. Initialize the
     * output latch LOW as part of configuring direction, including on retries. */
    if (!gpio_is_ready_dt(&trigger))
        return -ENODEV;
    int rc = gpio_pin_configure_dt(&trigger, GPIO_OUTPUT_INACTIVE);
#if defined(CONFIG_GLADE_MX1508)
    if (!gpio_is_ready_dt(&motor_in2))
        return -ENODEV;
    int other = gpio_pin_configure_dt(&motor_in2, GPIO_OUTPUT_INACTIVE);
    if (!rc)
        rc = other;
#endif
    return rc;
}
int gl_board_motor(uint8_t outputs) {
#if defined(CONFIG_GLADE_MX1508)
    /* Masked writes preserve unrelated LEDs/button GPIOs on the shared port.
     * In particular 11 -> 00 clears both bridge inputs with one OUTCLR write,
     * avoiding an intermediate one-sided drive when leaving active braking. */
    gpio_port_pins_t mask = BIT(trigger.pin) | BIT(motor_in2.pin);
    gpio_port_value_t value = ((outputs & 1) ? BIT(trigger.pin) : 0) |
                              ((outputs & 2) ? BIT(motor_in2.pin) : 0);
    return gpio_port_set_masked_raw(trigger.port, mask, value);
#else
    /* Logical HIGH releases the open-drain OEM button line; its own board
     * pull-up supplies HIGH. The nRF never sources the OEM input voltage. */
    return gl_board_trigger(outputs != 0);
#endif
}
int gl_board_button(void) { return gpio_pin_get_dt(&button); }
void gl_board_status(bool powered) {
    if (IS_ENABLED(CONFIG_GLADE_TEST_MODE))
        (void)gpio_pin_set_dt(&leds[0], powered);
}
