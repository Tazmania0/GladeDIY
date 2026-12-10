#include "actuator_fsm.h"

void gl_motor_off(struct gl_motor_fsm *m) {
    /* Clear drive/deadline, but retain operation identity for the result slot. */
    m->phase = GL_MOTOR_IDLE;
    m->outputs = 0;
    m->deadline = 0;
}
static int64_t ticks(const struct gl_motor_config *c, uint32_t ms) {
    /* Round up so fractional RTC ticks never shorten a requested dwell or
     * direction-change dead time. Widen first to avoid multiplication overflow. */
    return ((int64_t)ms * c->clock_hz + 999) / 1000;
}
static void phase(struct gl_motor_fsm *m, const struct gl_motor_config *c,
                  enum gl_motor_phase p, uint8_t outputs, uint32_t duration, int64_t now) {
    m->phase = p;
    m->outputs = outputs;
    m->deadline = now + ticks(c, duration);
}
bool gl_motor_begin(struct gl_motor_fsm *m, const struct gl_motor_config *c,
                    bool positioning, int64_t now) {
    if (m->phase != GL_MOTOR_IDLE)
        return false;
    m->positioning = positioning;
    if (!c->bridge) {
        /* OEM hardware owns the actual motor cycle: we only release its button
         * line HIGH, then return it LOW when this single phase completes. */
        if (positioning)
            return false;
        phase(m, c, GL_MOTOR_OEM, 1, c->pulse_ms, now);
        m->limit = m->deadline + ticks(c, 100);
    } else if (positioning) {
        /* Boot-only reverse uses its own duration/budget and never enters the
         * forward/brake spray path. Zero disables it at the controller level. */
        if (!c->initial_reverse_ms)
            return false;
        phase(m, c, GL_MOTOR_POSITION, 2, c->initial_reverse_ms, now);
        m->limit = m->deadline + ticks(c, 100);
    } else {
        /* Also covers an immediate forward request after boot reverse. */
        phase(m, c, GL_MOTOR_START_WAIT, 0, c->deadtime_ms, now);
        /* The extra 100 ms tolerates small ISR delays, not unlimited phase
         * extension. Account for both leading and direction-change coast. */
        m->limit = now + ticks(c, c->forward_ms) + ticks(c, c->brake_ms) +
                   ticks(c, c->reverse_ms) + 2 * ticks(c, c->deadtime_ms) + ticks(c, 100);
    }
    return true;
}
int gl_motor_advance(struct gl_motor_fsm *m, const struct gl_motor_config *c, int64_t now) {
    if (m->phase == GL_MOTOR_IDLE)
        return 0;
    /* Check the total budget before a phase deadline: even a late final callback
     * must report timeout rather than count a spray that exceeded its limit. */
    if (now >= m->limit) {
        gl_motor_off(m);
        return -1;
    }
    if (now < m->deadline)
        return 0;
    switch (m->phase) {
    case GL_MOTOR_START_WAIT:
        phase(m, c, GL_MOTOR_FORWARD, 1, c->forward_ms, now);
        break;
    case GL_MOTOR_FORWARD:
        /* 11 electrically brakes the motor; it supplies no static holding
         * torque. Valve retention during this pause needs mechanism testing. */
        phase(m, c, GL_MOTOR_BRAKE, 3, c->brake_ms, now);
        break;
    case GL_MOTOR_BRAKE:
        /* Always coast 00 before reverse 01; never jump straight from brake. */
        phase(m, c, GL_MOTOR_DEADTIME, 0, c->deadtime_ms, now);
        break;
    case GL_MOTOR_DEADTIME:
        phase(m, c, GL_MOTOR_REVERSE, 2, c->reverse_ms, now);
        break;
    default:
        /* Positioning, OEM pulse and reverse are terminal phases. */
        gl_motor_off(m);
        return 1;
    }
    return 0;
}
