#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "app/controller.h"
#include "app/actuator.h"
#include "board/board_pins.h"
#include "zigbee/zigbee_device.h"
#include "firmware_info.h"
LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);
int main(void) {
    /* Safe GPIO levels precede NVS/stack startup. The controller initializes
     * the actuator before Zigbee, so a boot reverse can finish independently. */
    LOG_INF("Glade native controller starting (%s)", GL_FIRMWARE_BUILD_ID);
    int rc = gl_board_motor(0);
    if (!rc)
        rc = gl_controller_init();
    if (rc) {
        gl_actuator_stop();
        LOG_ERR("Initialization failed: %d", rc);
        return rc;
    }
    if (!IS_ENABLED(CONFIG_GLADE_NO_RADIO_DIAGNOSTIC))
        gl_zigbee_init();
    gl_controller_run();
    /* The normal run loop is permanent. If it ever returns, fail closed rather
     * than relying on a later watchdog reset to remove motor drive. */
    gl_actuator_stop();
    return -EIO;
}
