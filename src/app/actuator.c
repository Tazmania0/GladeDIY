#include "actuator.h"
#include "actuator_fsm.h"
#include "battery.h"
#include "board/board_pins.h"
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/timer/nrf_rtc_timer.h>

/* This board uses the same continuously running RTC for cycles and kernel
 * ticks. Read it directly: uptime inside a timeout callback is backdated. */
BUILD_ASSERT(CONFIG_NRF_RTC_TIMER &&
             CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC == CONFIG_SYS_CLOCK_TICKS_PER_SEC,
             "Actuator absolute deadlines require the nRF RTC tick clock");

/* Backend and calibration are build-time choices; they create no extra Zigbee
 * settings and do not change the persisted application record. */
static const struct gl_motor_config config = {
    .bridge = IS_ENABLED(CONFIG_GLADE_MX1508),
    .clock_hz = CONFIG_SYS_CLOCK_TICKS_PER_SEC,
    .initial_reverse_ms = CONFIG_GLADE_INITIAL_REVERSE_MS,
    .forward_ms = CONFIG_GLADE_FORWARD_MS,
    .brake_ms = CONFIG_GLADE_BRAKE_MS,
    .reverse_ms = CONFIG_GLADE_REVERSE_MS,
    .deadtime_ms = CONFIG_GLADE_DIRECTION_DEADTIME_MS,
    .pulse_ms = CONFIG_GLADE_TRIGGER_PULSE_MS,
};
static struct gl_motor_fsm motor;
static struct k_spinlock lock;
/* The ISR publishes a single completion slot. Keeping pending set prevents a
 * subsequent start from overwriting a result before the controller counts it. */
static struct gl_actuator_result result;
static bool pending;
static void (*notify_controller)(void);
static void step(struct k_timer *timer);
static void cutoff(struct k_timer *timer);
K_TIMER_DEFINE(phase_timer, step, NULL);
/* Separate from the rearmed phase timer: phase delays cannot extend this fixed
 * cycle budget. Both are software timers and still require working interrupts. */
K_TIMER_DEFINE(cutoff_timer, cutoff, NULL);

/* All output changes and timer ownership are serialized, including ISR expiry.
 * No ADC, flash, logs, mutex, or Zigbee calls are permitted under this lock. */
static void finish_locked(int status, int64_t now) {
    /* Always attempt safe-off, including when the preceding GPIO write failed.
     * A failed final off write must not be reported as a successful spray. */
    int off_rc = gl_board_motor(0);
    gl_motor_off(&motor);
    k_timer_stop(&phase_timer);
    k_timer_stop(&cutoff_timer);
    /* The FSM deliberately retains positioning when off, so boot reverse can
     * use this same completion path without consuming a can or lifetime use. */
    result = (struct gl_actuator_result){status ? status : off_rc, motor.positioning,
                                         k_ticks_to_ms_floor64(now)};
    pending = true;
}
static void step(struct k_timer *timer) {
    ARG_UNUSED(timer);
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool finished = false;
    if (motor.phase != GL_MOTOR_IDLE) {
        /* Zephyr may be draining old timer expiries after an interrupt delay.
         * Read physical RTC time, not the expired event's logical timestamp. */
        int64_t now = z_nrf_rtc_timer_read();
        enum gl_motor_phase previous = motor.phase;
        int outcome = gl_motor_advance(&motor, &config, now);
        int rc = gl_board_motor(motor.outputs);
        if (outcome || rc) {
            finish_locked(rc ? rc : (outcome < 0 ? -ETIMEDOUT : 0), now);
            finished = true;
        } else {
            /* Anchor the full next duration after the actual GPIO transition. */
            if (motor.phase != previous)
                motor.deadline += z_nrf_rtc_timer_read() - now;
            /* Relative rearming in a timeout callback uses its scheduled time
             * and could replay multiple overdue phases in the same interrupt. */
            k_timer_start(&phase_timer, K_TIMEOUT_ABS_TICKS(motor.deadline), K_NO_WAIT);
        }
    }
    k_spin_unlock(&lock, key);
    /* Do not notify under the motor lock: the queue and controller use their
     * own synchronization. Notification never performs Zigbee work here. */
    if (finished && notify_controller)
        notify_controller();
}
static void cutoff(struct k_timer *timer) {
    ARG_UNUSED(timer);
    k_spinlock_key_t key = k_spin_lock(&lock);
    /* A phase callback can finish/abort first when both deadlines are overdue.
     * Ignore the already-idle case rather than publishing a second result. */
    bool finished = motor.phase != GL_MOTOR_IDLE;
    if (finished)
        finish_locked(-ETIMEDOUT, z_nrf_rtc_timer_read());
    k_spin_unlock(&lock, key);
    if (finished && notify_controller)
        notify_controller();
}
int gl_actuator_init(void (*notify)(void)) {
    notify_controller = notify;
    return gl_board_motor(0);
}
bool gl_actuator_busy(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool busy = pending || motor.phase != GL_MOTOR_IDLE;
    k_spin_unlock(&lock, key);
    return busy;
}
int gl_actuator_start(bool positioning) {
    if (gl_actuator_busy())
        return -EBUSY;
    if (config.bridge) {
        /* Fresh raw MCU VDD, not the cached HA reading or AA percentage curve.
         * This only protects a shared, tracking supply; USB can mask pack sag.
         * ADC work stays outside the spinlock because it may wait for an IRQ. */
        uint16_t mv;
        int rc = gl_battery_read(&mv);
        if (rc)
            return rc;
        if (mv < CONFIG_GLADE_MOTOR_MIN_MV)
            return -EAGAIN;
    }
    k_spinlock_key_t key = k_spin_lock(&lock);
    int rc = 0;
    /* Recheck after ADC conversion: no other caller may acquire the actuator
     * during that wait and then be overwritten by this start attempt. */
    if (pending || motor.phase != GL_MOTOR_IDLE) {
        rc = -EBUSY;
    } else {
        /* Reinitialize LOW before each attempt, including after a GPIO failure. */
        rc = gl_board_motor_prepare();
        int64_t now = z_nrf_rtc_timer_read();
        if (!rc && !gl_motor_begin(&motor, &config, positioning, now))
            rc = -EINVAL;
        if (!rc)
            rc = gl_board_motor(motor.outputs);
        if (rc) {
            (void)gl_board_motor(0);
            gl_motor_off(&motor);
        } else {
            /* Full first-phase dwell starts after writing its outputs, while
             * the original whole-cycle limit remains fixed from acceptance. */
            motor.deadline += z_nrf_rtc_timer_read() - now;
            k_timer_start(&cutoff_timer, K_TIMEOUT_ABS_TICKS(motor.limit), K_NO_WAIT);
            k_timer_start(&phase_timer, K_TIMEOUT_ABS_TICKS(motor.deadline), K_NO_WAIT);
        }
    }
    k_spin_unlock(&lock, key);
    return rc;
}
bool gl_actuator_collect(struct gl_actuator_result *out) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool ready = pending;
    if (ready) {
        *out = result;
        pending = false;
    }
    k_spin_unlock(&lock, key);
    return ready;
}
void gl_actuator_stop(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool finished = motor.phase != GL_MOTOR_IDLE;
    if (finished)
        finish_locked(-ECANCELED, z_nrf_rtc_timer_read());
    else
        (void)gl_board_motor(0);
    k_spin_unlock(&lock, key);
    if (finished && notify_controller)
        notify_controller();
}
