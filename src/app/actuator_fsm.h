#ifndef GL_ACTUATOR_FSM_H
#define GL_ACTUATOR_FSM_H
#include <stdbool.h>
#include <stdint.h>

/* Pure timing model: no GPIO, kernel timers, ADC, persistence or Zigbee calls.
 * The driver applies outputs and schedules the absolute deadlines returned here.
 * Output bits are IN1/IN2 for MX1508, or released-HIGH for OEM. */
enum gl_motor_phase { GL_MOTOR_IDLE, GL_MOTOR_POSITION, GL_MOTOR_START_WAIT,
                      GL_MOTOR_FORWARD, GL_MOTOR_BRAKE, GL_MOTOR_DEADTIME,
                      GL_MOTOR_REVERSE, GL_MOTOR_OEM };
struct gl_motor_config {
    bool bridge;
    uint32_t clock_hz; /* Nonzero timebase; durations below remain milliseconds. */
    uint32_t initial_reverse_ms, forward_ms, brake_ms, reverse_ms, deadtime_ms, pulse_ms;
};
struct gl_motor_fsm {
    enum gl_motor_phase phase;
    uint8_t outputs;
    int64_t deadline, limit; /* Absolute ticks in the configured clock domain. */
    bool positioning; /* Retained through off so completion can identify boot. */
};
bool gl_motor_begin(struct gl_motor_fsm *m, const struct gl_motor_config *c,
                    bool positioning, int64_t now);
/* Advance at most one phase using real time in clock_hz ticks. Returns 1 on
 * completion, -1 on timeout, 0 otherwise (including an early call or idle).
 * Late calls do not replay missed phases or extend the overall cycle budget. */
int gl_motor_advance(struct gl_motor_fsm *m, const struct gl_motor_config *c, int64_t now);
void gl_motor_off(struct gl_motor_fsm *m);
#endif
