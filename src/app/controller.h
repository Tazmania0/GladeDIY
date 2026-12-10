#ifndef GL_CONTROLLER_H
#define GL_CONTROLLER_H
#include "core.h"
/* Coherent copy for Zigbee reporting. Unknown age is -1; unknown VDD is 0xffff.
 * reset_active means armed replacement, not an already-reset can counter.
 * Obtain a snapshot through the API; never retain controller-owned pointers. */
struct gl_snapshot {
    struct gl_config config;
    struct gl_can can;
    uint32_t spray_count;
    int64_t last_spray_ms;
    uint16_t battery_mv;
    bool usb_powered, trigger_active, storage_fault, reset_active, manual_active;
};
int gl_controller_init(void);
void gl_controller_run(void);
void gl_controller_snapshot(struct gl_snapshot *out);
int gl_controller_configure(const struct gl_config *c);
int gl_controller_set_enabled(bool enabled);
int gl_controller_set_interval(uint16_t minutes);
int gl_controller_manual(bool active);
int gl_controller_can_capacity(uint32_t capacity);
/* ON arms a RAM-only replacement for the next spray; OFF cancels it. */
int gl_controller_can_reset(bool pending);
#endif
