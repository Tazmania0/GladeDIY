#include "controller.h"
#include "battery.h"
#include "actuator.h"
#include "board/board_pins.h"
#include "settings_store.h"
#include "zigbee/zigbee_device.h"
#include <limits.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(controller, LOG_LEVEL_INF);
/* Application owner: serialize UI/button requests, settings, schedule and
 * accounting here. Motor phases run independently in actuator timer interrupts,
 * even when this thread or the Zigbee stack is delayed. */
enum event_kind { EVENT_WAKE, EVENT_BUTTON };
struct event {
    enum event_kind kind;
    bool level;
    int64_t ms;
};
K_MSGQ_DEFINE(events, sizeof(struct event), 64, 8);
/* Public setters may run on the Zigbee thread. Protect snapshot and scheduler
 * updates together so reporting and concurrent writes never see partial state. */
K_MUTEX_DEFINE(state_lock);
static struct gl_snapshot state;
static struct gl_timer timer;
static struct gl_button button;
static bool storage_loaded, button_level, manual_active;
static int64_t button_deadline = -1;
static uint32_t pending_can_token;
/* Exclude a cycle accepted before a new-can arm. Despite its historical name,
 * trigger_released tracks either backend until completion is collected. */
static bool reset_skip_trigger;
static bool trigger_released;
/* Unlike until_ms, this request cannot expire while the controller is delayed.
 * It holds one manual/overdue-enable request, never a queued second cycle. */
static bool spray_pending;
static int64_t save_retry;
static int64_t flash_after_ms;
static bool storage_dirty;
static bool boot_spray_counted;
static void record_boot_spray(int64_t now);
static atomic_t lost_edges;
static const struct device *wdt = DEVICE_DT_GET(DT_ALIAS(watchdog0));
static int wdt_channel;
static void wake(void) {
    /* Wake messages carry no state: protected RAM is updated first. A full
     * queue already guarantees that the controller has work to service. */
    struct event e = {.kind = EVENT_WAKE};
    (void)k_msgq_put(&events, &e, K_NO_WAIT);
}
static void input(bool level, int64_t ms) {
    /* If edges are lost, resynchronize instead of interpreting half a tap as a
     * spray, toggle or pairing hold. Keep the callback nonblocking. */
    struct event e = {EVENT_BUTTON, level, ms};
    if (k_msgq_put(&events, &e, K_NO_WAIT))
        atomic_set(&lost_edges, 1);
}
int gl_controller_init(void) {
    /* Can replacement is a RAM-only intention. Reboot must cancel an unconsumed
     * arm rather than silently registering a can from an old user request. */
    state.reset_active = false;
    pending_can_token = 0;
    reset_skip_trigger = false;
    spray_pending = false;
    state.battery_mv = UINT16_MAX;
    state.last_spray_ms = -1;
    int rc = gl_settings_load(&state.config, &state.spray_count, &state.can);
    storage_loaded = rc == 0;
    if (rc) {
        gl_config_default(&state.config);
        gl_can_default(&state.can);
        state.storage_fault = true;
        LOG_ERR("Settings unavailable: %d", rc);
    }
    rc = gl_board_init(input);
    if (rc)
        return rc;
    rc = gl_actuator_init(wake);
    if (rc)
        return rc;
    int pressed = gl_board_button();
    if (pressed < 0)
        return -EIO;
    button_level = pressed != 0;
    /* A button held at power-up is suppressed until release, preventing an
     * unintended spray or pairing reset during startup. */
    button = (struct gl_button){.pressed = button_level, .held = button_level};
    gl_timer_restart(&timer, &state.config, k_uptime_get());
    if (!device_is_ready(wdt))
        return -ENODEV;
    /* System/stack recovery watchdog, not the motor's short cycle cutoff. */
    struct wdt_timeout_cfg timeout = {.window = {.min = 0, .max = 120000},
                                      .flags = WDT_FLAG_RESET_SOC};
    wdt_channel = wdt_install_timeout(wdt, &timeout);
    if (wdt_channel < 0)
        return wdt_channel;
    rc = wdt_setup(wdt, WDT_OPT_PAUSE_HALTED_BY_DBG);
    if (rc)
        return rc;
    if (gl_settings_is_fresh())
        storage_dirty = true; /* Persist the install marker even without boot accounting. */
    record_boot_spray(k_uptime_get());
    if (IS_ENABLED(CONFIG_GLADE_MX1508) && CONFIG_GLADE_INITIAL_REVERSE_MS > 0) {
        rc = gl_actuator_start(true);
        if (rc)
            LOG_WRN("Boot positioning skipped: %d", rc);
        else
            LOG_INF("Boot positioning reverse: %u ms", CONFIG_GLADE_INITIAL_REVERSE_MS);
        state.trigger_active = gl_actuator_busy();
    }
    return 0;
}
void gl_controller_snapshot(struct gl_snapshot *out) {
    k_mutex_lock(&state_lock, K_FOREVER);
    *out = state;
    out->manual_active = manual_active;
    k_mutex_unlock(&state_lock);
}
/* Called with state_lock held. Queued requests, physical motor activity and
   the subsequent quiet window must finish before application NVS can write. */
static bool flash_busy(int64_t now) {
    /* Busy includes an uncollected completion, closing the gap between physical
     * stop and installing its quiet window. SDK Zigbee writes are outside this
     * application-NVS guard; delaying them here could stall stack processing. */
    return spray_pending || state.trigger_active || gl_actuator_busy() ||
           now < timer.until_ms || now < flash_after_ms;
}
static int persist_locked(const struct gl_config *c, const struct gl_can *can) {
    /* Idle writes save before committing the candidate to RAM. During a guarded
     * motor window, accept in RAM and later save the latest combined state. */
    if (flash_busy(k_uptime_get())) {
        storage_dirty = true;
        return 0; /* Accepted in RAM; the controller flushes after the motor window. */
    }
    int rc = gl_settings_save(c, state.spray_count, can);
    state.storage_fault = rc != 0;
    if (!rc) {
        storage_loaded = true;
        storage_dirty = false;
        save_retry = 0;
    }
    return rc;
}
static void flush_settings(int64_t now) {
    if (!storage_dirty || flash_busy(now) || now < save_retry)
        return;
    /* Retain dirty RAM on failure and back off instead of repeatedly trying
     * flash on every wake. Storage fault exposes the failed persistence. */
    if (persist_locked(&state.config, &state.can))
        save_retry = k_uptime_get() + 60000;
}
static int configure_locked(const struct gl_config *c) {
    struct gl_config previous = state.config;
    bool changed =
        c->enabled != previous.enabled || c->interval_minutes != previous.interval_minutes;
    if (!changed && storage_loaded && !state.storage_fault)
        return 0;
    int rc = persist_locked(c, &state.can);
    if (!rc) {
        /* Flash reclamation may take longer than the GPIO pulse: start its
           timing after persistence, not before a potentially slow save. */
        int64_t now = k_uptime_get();
        bool due = gl_spray_due_on_enable(&previous, c, state.last_spray_ms, now);
        state.config = *c;
        if (changed) {
            /* Interval edits retain elapsed time; enable changes restart the
             * schedule and use a separate one-shot overdue check below. */
            if (c->enabled == previous.enabled)
                gl_timer_change_interval(&timer, previous.interval_minutes, c->interval_minutes);
            else
                gl_timer_reconfigure(&timer, c, now);
            /* Never overlap a queued or accepted cycle, even if its request
             * window expired before completion reached the controller. */
            if (due && !spray_pending && !state.trigger_active && !gl_actuator_busy() &&
                gl_timer_trigger_once(&timer, c, now, CONFIG_GLADE_TRIGGER_PULSE_MS)) {
                spray_pending = true;
                LOG_INF("Automatic enabled: last spray overdue; triggering once");
            }
        }
    }
    return rc;
}
int gl_controller_configure(const struct gl_config *c) {
    if (!gl_config_valid(c))
        return -EINVAL;
    k_mutex_lock(&state_lock, K_FOREVER);
    int rc = configure_locked(c);
    k_mutex_unlock(&state_lock);
    if (!rc)
        wake();
    return rc;
}
int gl_controller_set_enabled(bool enabled) {
    /* Copy under the lock: separate enable/interval writes must not restore a
     * stale value of the field that the other request has just changed. */
    k_mutex_lock(&state_lock, K_FOREVER);
    struct gl_config c = state.config;
    c.enabled = enabled;
    int rc = configure_locked(&c);
    k_mutex_unlock(&state_lock);
    if (!rc)
        wake();
    return rc;
}
int gl_controller_set_interval(uint16_t minutes) {
    if (minutes < 1 || minutes > 1440)
        return -EINVAL;
    k_mutex_lock(&state_lock, K_FOREVER);
    struct gl_config c = state.config;
    c.interval_minutes = minutes;
    int rc = configure_locked(&c);
    k_mutex_unlock(&state_lock);
    if (!rc)
        wake();
    return rc;
}
int gl_controller_manual(bool active) {
    k_mutex_lock(&state_lock, K_FOREVER);
    if (active && !spray_pending && !state.trigger_active && !gl_actuator_busy() &&
        gl_timer_trigger_once(&timer, &state.config, k_uptime_get(), CONFIG_GLADE_TRIGGER_PULSE_MS)) {
        spray_pending = true;
        manual_active = true;
    }
    /* Momentary OFF acknowledges the UI reset; it does not abort a cycle.
     * This switch requests one spray rather than directly controlling power. */
    k_mutex_unlock(&state_lock);
    wake();
    return 0;
}
static int save_can(const struct gl_can *can) {
    if (!storage_loaded)
        return -EIO;
    int rc = persist_locked(&state.config, can);
    if (!rc) {
        state.can = *can;
    }
    return rc;
}
int gl_controller_can_capacity(uint32_t capacity) {
    if (!capacity || capacity > GL_CAN_MAX_CAPACITY)
        return -EINVAL;
    k_mutex_lock(&state_lock, K_FOREVER);
    struct gl_can c = state.can;
    c.capacity = capacity;
    int rc = save_can(&c);
    k_mutex_unlock(&state_lock);
    if (!rc)
        wake();
    return rc;
}
int gl_controller_can_reset(bool pending) {
    k_mutex_lock(&state_lock, K_FOREVER);
    int rc = 0;
    if (!pending) {
        state.reset_active = false;
        pending_can_token = 0;
        reset_skip_trigger = false;
    } else if (!storage_loaded || !gl_can_valid(&state.can)) {
        rc = !storage_loaded ? -EIO : -EINVAL;
    } else if (!state.reset_active) {
        state.reset_active = true;
        /* Reserve a nonzero registration generation without altering use or
         * tracking yet. The eventual successful spray consumes this token. */
        pending_can_token = state.can.reset_token == UINT32_MAX ? 1 : state.can.reset_token + 1;
        /* An already accepted cycle belongs to the old can. Repeated ON
           writes must not move the pending request onto that cycle. */
        reset_skip_trigger = trigger_released;
        LOG_INF("New can armed; next spray will register it, OFF cancels");
    }
    k_mutex_unlock(&state_lock);
    if (!rc)
        wake();
    return rc;
}
static void count_spray(int64_t now) {
    gl_timer_activity(&timer, &state.config, now);
    if (state.spray_count < UINT32_MAX)
        state.spray_count++;
    gl_can_spray(&state.can);
    state.last_spray_ms = now;
    /* These remain estimates without spray feedback. Reserve the quiet period
     * from actuator completion (or assumed OEM startup) before making NVS dirty. */
    flash_after_ms = now + CONFIG_GLADE_MOTOR_QUIET_MS;
    if (storage_loaded)
        storage_dirty = true;
    LOG_INF("Estimated spray recorded: lifetime %u, can used %u", state.spray_count, state.can.used);
}
static void record_boot_spray(int64_t now) {
    if (!IS_ENABLED(CONFIG_GLADE_OEM_BOOT_SPRAY) || boot_spray_counted)
        return;
    boot_spray_counted = true;
    count_spray(now); /* Estimate only; do not release the GPIO or change OFF. */
    LOG_INF("Counted one assumed OEM startup spray");
}
static void complete_spray(int64_t now) {
    /* Register before incrementing, making the consuming spray use #1 of the
     * replacement. An arm made during an older cycle skips that completion. */
    if (state.reset_active) {
        if (reset_skip_trigger) {
            reset_skip_trigger = false;
        } else {
            (void)gl_can_reset(&state.can, pending_can_token);
            state.reset_active = false;
            pending_can_token = 0;
            LOG_INF("New can registered on completed spray");
        }
    }
    count_spray(now); /* Includes this first spray in the newly registered can. */
}
static int drive_trigger(bool released, int64_t now) {
    /* Shared request/completion adapter. 'released' means service the accepted
     * cycle, not a raw GPIO level; false never aborts a running operation. */
    if (released && !trigger_released) {
        spray_pending = false;
        int rc = gl_actuator_start(false);
        if (rc) {
            /* Do not spin on an overdue automatic deadline after low voltage or
             * GPIO failure. Preserve the can arm and wait a full interval. */
            timer.until_ms = 0;
            gl_timer_activity(&timer, &state.config, now);
            manual_active = false;
            state.trigger_active = false;
            flash_after_ms = now + CONFIG_GLADE_MOTOR_QUIET_MS;
            LOG_WRN("Spray start rejected: %d", rc);
            return rc;
        }
        trigger_released = true; /* Accepted cycle, not a physical GPIO level. */
        gl_board_status(true);
        LOG_INF("Spray cycle started");
    }
    struct gl_actuator_result result;
    if (gl_actuator_collect(&result)) {
        trigger_released = false;
        timer.until_ms = 0;
        manual_active = false;
        state.trigger_active = false;
        gl_board_status(false);
        flash_after_ms = result.finished_ms + CONFIG_GLADE_MOTOR_QUIET_MS;
        if (result.status) {
            /* Partial movement is not a completed sequence. Keep any can arm
             * for the next successful cycle, including one armed mid-failure. */
            reset_skip_trigger = false;
            gl_timer_activity(&timer, &state.config, now);
            LOG_ERR("Motor cycle stopped: %d", result.status);
        } else if (!result.positioning) {
            complete_spray(result.finished_ms);
        } else {
            LOG_INF("Boot positioning complete");
        }
    }
    return 0;
}
static void shorten(int64_t candidate, int64_t *deadline) {
    if (candidate >= 0 && candidate < *deadline)
        *deadline = candidate;
}
void gl_controller_run(void) {
    int64_t maintenance = 0, battery = 0;
    struct event event = {.kind = EVENT_WAKE};
    for (;;) {
        k_mutex_lock(&state_lock, K_FOREVER);
        int64_t now = k_uptime_get();
        if (atomic_set(&lost_edges, 0)) {
            k_msgq_purge(&events);
            event.kind = EVENT_WAKE; /* Discard stale edges after resynchronizing. */
            button_level = gl_board_button() > 0;
            button = (struct gl_button){.pressed = button_level, .held = true, .since_ms = now};
            button_deadline = -1;
            LOG_WRN("GPIO overflow: resynchronized");
        }
        if (event.kind == EVENT_BUTTON) {
            button_level = event.level;
            button_deadline = event.ms + 20;
        }
        enum gl_button_action action = GL_BUTTON_NONE;
        /* Drain edges before interpreting dwell: a queued release must not be
         * mistaken for a button that is still held for a long-press action. */
        if (k_msgq_num_used_get(&events) == 0) {
            if (button_deadline >= 0 && now >= button_deadline) {
                bool pressed = button_level && gl_board_button() > 0;
                if (pressed && !button.pressed)
                    gl_zigbee_interaction();
                action = gl_button_update(&button, pressed, now);
                button_deadline = -1;
            } else if (button.pressed && gl_board_button() > 0)
                action = gl_button_update(&button, true, now);
        }
        if (action == GL_BUTTON_MANUAL) {
            if (!spray_pending && !state.trigger_active && !gl_actuator_busy() &&
                gl_timer_trigger_once(&timer, &state.config, now, CONFIG_GLADE_TRIGGER_PULSE_MS)) {
                spray_pending = true;
                manual_active = true;
            }
        } else if (action == GL_BUTTON_TOGGLE) {
            struct gl_config c = state.config;
            c.enabled = !c.enabled;
            int rc = configure_locked(&c);
            LOG_INF("Automatic toggle: enabled=%u status=%d", (unsigned)state.config.enabled, rc);
        }
        if (action == GL_BUTTON_PAIR)
            gl_zigbee_pair();
        /* Pending manual requests survive delayed servicing. Consider scheduled
         * spraying only while idle; active cycles cannot queue a catch-up. */
        bool request = !trigger_released && !gl_actuator_busy() &&
                       (spray_pending || gl_timer_update(&timer, &state.config, now,
                                                        CONFIG_GLADE_TRIGGER_PULSE_MS));
        (void)drive_trigger(request || trigger_released, now);
        state.trigger_active = gl_actuator_busy();
        bool usb = gl_battery_usb_powered();
        if (usb != state.usb_powered) {
            state.usb_powered = usb;
            battery = now; /* Refresh immediately when switching power sources. */
        }
        if (now >= battery) {
            if (!state.trigger_active) {
                if (gl_battery_read(&state.battery_mv))
                    state.battery_mv = UINT16_MAX;
                battery = now + 3600000;
            } else
                battery = now + 30000; /* MCU rail reading outside the trigger pulse. */
        }
        flush_settings(now);
        if (now >= maintenance) {
            LOG_INF("Status: enabled %u interval %u min, sprays %u, used %u",
                    (unsigned)state.config.enabled, state.config.interval_minutes,
                    state.spray_count, state.can.used);
            gl_zigbee_diagnostics();
            if (gl_zigbee_healthy())
                (void)wdt_feed(wdt, wdt_channel);
            maintenance = now + 30000;
        }
        /* Sleep to the earliest useful deadline or queue wake. Actuator timers
         * wake us on completion; this loop never times individual motor phases. */
        int64_t deadline = maintenance;
        shorten(battery, &deadline);
        if (storage_dirty && !state.trigger_active && now >= timer.until_ms)
            shorten(MAX(flash_after_ms, save_retry), &deadline);
        shorten(button_deadline, &deadline);
        if (state.config.enabled && !state.trigger_active)
            shorten(timer.next_ms, &deadline);
        if (timer.until_ms > now)
            shorten(timer.until_ms, &deadline);
        k_mutex_unlock(&state_lock);
        /* Outside state_lock: the stack callback takes a fresh snapshot and may
         * execute concurrently with the next controller/API operation. */
        gl_zigbee_publish();
        if (k_msgq_get(&events, &event, K_MSEC(MAX(1, deadline - k_uptime_get()))))
            event.kind = EVENT_WAKE;
    }
}
