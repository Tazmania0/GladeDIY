#ifndef GLADE_CORE_H
#define GLADE_CORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define GL_RECORD_BYTES 28
#define GL_CAN_DEFAULT_CAPACITY 2400
#define GL_CAN_MAX_CAPACITY 100000
/* Hardware-independent models exercised by host tests. Application times use
 * boot-relative milliseconds, unlike the motor FSM's configurable tick clock.
 * No wall clock/timezone is needed for interval spraying. */
/* Two alkaline AA cells: estimated pack voltage and half-percent ZCL units. */
void gl_aa_battery_zcl(uint16_t supply_mv, bool usb_powered, unsigned offset_mv,
                       uint8_t *voltage, uint8_t *percentage);
struct gl_config {
    uint16_t interval_minutes;
    bool enabled;
};
struct gl_can {
    uint32_t used, capacity, reset_token;
    bool tracking; /* False means no registered can; remaining is unknown. */
};
struct gl_rejoin_policy {
    int64_t deadline_ms, stop_at_ms;
    unsigned step;
};
void gl_rejoin_reset(struct gl_rejoin_policy *p);
bool gl_rejoin_due(struct gl_rejoin_policy *p, bool online, bool commissioning, int64_t now,
                   int64_t window);
void gl_config_default(struct gl_config *c);
bool gl_config_valid(const struct gl_config *c);
void gl_can_default(struct gl_can *c);
bool gl_can_valid(const struct gl_can *c);
void gl_can_spray(struct gl_can *c);
bool gl_can_reset(struct gl_can *c, uint32_t token);
uint32_t gl_can_remaining(const struct gl_can *c);
uint8_t gl_can_percent(const struct gl_can *c);
bool gl_can_low(const struct gl_can *c);
uint32_t gl_crc32(const uint8_t *data, size_t len);
void gl_record_encode(const struct gl_config *c, uint32_t count, const struct gl_can *can,
                      uint8_t *out);
bool gl_record_decode(struct gl_config *c, uint32_t *count, struct gl_can *can, const uint8_t *in,
                      size_t len);
/* Shared schedule/request model. next_ms is the automatic due time; until_ms
 * coalesces one-shot requests. Neither is an MX1508 phase deadline: physical
 * completion comes from the independent actuator. */
struct gl_timer {
    int64_t next_ms, until_ms;
};
void gl_timer_restart(struct gl_timer *t, const struct gl_config *c, int64_t now);
void gl_timer_activity(struct gl_timer *t, const struct gl_config *c, int64_t now);
void gl_timer_manual(struct gl_timer *t, const struct gl_config *c, int64_t now, uint32_t duration);
bool gl_timer_trigger_once(struct gl_timer *t, const struct gl_config *c, int64_t now, uint32_t duration);
void gl_timer_reconfigure(struct gl_timer *t, const struct gl_config *c, int64_t now);
void gl_timer_change_interval(struct gl_timer *t, uint16_t previous_minutes, uint16_t minutes);
bool gl_spray_due_on_enable(const struct gl_config *previous, const struct gl_config *next,
                           int64_t last_spray_ms, int64_t now);
bool gl_timer_update(struct gl_timer *t, const struct gl_config *c, int64_t now, uint32_t duration);
struct gl_button {
    /* held suppresses actions until release after startup/edge-loss recovery. */
    bool pressed, held;
    int64_t since_ms;
};
enum gl_button_action { GL_BUTTON_NONE, GL_BUTTON_MANUAL, GL_BUTTON_TOGGLE, GL_BUTTON_PAIR };
enum gl_button_action gl_button_update(struct gl_button *b, bool pressed, int64_t now);
struct gl_detector {
    /* Optional pulse filter; neither current backend wires a detector input. */
    bool level, counted;
    int64_t since_ms;
};
void gl_detector_init(struct gl_detector *d, bool level, int64_t now);
bool gl_detector_update(struct gl_detector *d, bool level, int64_t now);
int64_t gl_detector_deadline(const struct gl_detector *d);
#endif
