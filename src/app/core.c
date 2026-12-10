#include "core.h"
#include <limits.h>
#include <string.h>
/* Byte-wise little-endian access avoids structure padding/alignment and keeps
 * the stored record identical between the MCU and host-side test compiler. */
static uint16_t get16(const uint8_t *p) { return p[0] | ((uint16_t)p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | ((uint32_t)get16(p + 2) << 16); }
static void put16(uint8_t *p, uint16_t v) {
    p[0] = v;
    p[1] = v >> 8;
}
static void put32(uint8_t *p, uint32_t v) {
    put16(p, v);
    put16(p + 2, v >> 16);
}
void gl_config_default(struct gl_config *c) {
    *c = (struct gl_config){.interval_minutes = 60, .enabled = true};
}
bool gl_config_valid(const struct gl_config *c) {
    return c && c->interval_minutes >= 1 && c->interval_minutes <= 1440;
}
uint32_t gl_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = UINT32_MAX;
    while (len--) {
        crc ^= *data++;
        for (unsigned i = 0; i < 8; i++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}
void gl_record_encode(const struct gl_config *c, uint32_t count, const struct gl_can *can,
                      uint8_t *out) {
    /* Stable 28-byte layout: GI signature, format, enabled, interval:u16,
     * tracking, reserved, lifetime:u32, used:u32, capacity:u32, reset_token:u32,
     * then CRC32 of the preceding 24 bytes. Changing it needs a migration. */
    memset(out, 0, GL_RECORD_BYTES);
    out[0] = 'G';
    out[1] = 'I';
    out[2] = 1;
    out[3] = c->enabled;
    put16(out + 4, c->interval_minutes);
    out[6] = can->tracking;
    put32(out + 8, count);
    put32(out + 12, can->used);
    put32(out + 16, can->capacity);
    put32(out + 20, can->reset_token);
    put32(out + 24, gl_crc32(out, 24));
}
bool gl_record_decode(struct gl_config *c, uint32_t *count, struct gl_can *can, const uint8_t *in,
                      size_t len) {
    /* Validate into local candidates first: malformed flash must not partially
     * replace the caller's defaults or leave a half-valid registration. */
    if (len != GL_RECORD_BYTES || in[0] != 'G' || in[1] != 'I' || in[2] != 1 || in[3] > 1 ||
        in[6] > 1 || in[7] || get32(in + 24) != gl_crc32(in, 24))
        return false;
    struct gl_config cfg = {.interval_minutes = get16(in + 4), .enabled = in[3]};
    struct gl_can candidate = {.used = get32(in + 12),
                               .capacity = get32(in + 16),
                               .reset_token = get32(in + 20),
                               .tracking = in[6]};
    if (!gl_config_valid(&cfg) || !gl_can_valid(&candidate) ||
        (candidate.tracking && !candidate.reset_token))
        return false;
    *c = cfg;
    *can = candidate;
    *count = get32(in + 8);
    return true;
}
void gl_timer_restart(struct gl_timer *t, const struct gl_config *c, int64_t now) {
    t->next_ms = now + (int64_t)c->interval_minutes * 60000;
    t->until_ms = 0;
}
void gl_timer_activity(struct gl_timer *t, const struct gl_config *c, int64_t now) {
    t->next_ms = now + (int64_t)c->interval_minutes * 60000;
}
void gl_timer_manual(struct gl_timer *t, const struct gl_config *c, int64_t now,
                     uint32_t duration) {
    /* A manual request restarts the automatic interval too. The controller
     * later anchors it to successful physical command completion. */
    t->until_ms = now + duration;
    gl_timer_activity(t, c, now);
}
bool gl_timer_trigger_once(struct gl_timer *t, const struct gl_config *c, int64_t now,
                           uint32_t duration) {
    if (now < t->until_ms)
        return false; /* Coalesce retries: never prolong a released HIGH pulse. */
    gl_timer_manual(t, c, now, duration);
    return true;
}
void gl_timer_reconfigure(struct gl_timer *t, const struct gl_config *c, int64_t now) {
    int64_t until = t->until_ms;
    gl_timer_restart(t, c, now);
    if (until > now)
        t->until_ms = until; /* Finish an already accepted HIGH -> LOW command. */
}
void gl_timer_change_interval(struct gl_timer *t, uint16_t previous_minutes, uint16_t minutes) {
    /* next_ms already includes the old interval from boot, enable, or the last
       trigger activity. Keep that origin when editing the interval, including
       an overdue deadline. The controller will issue at most one spray. */
    t->next_ms += ((int64_t)minutes - previous_minutes) * 60000;
}
bool gl_spray_due_on_enable(const struct gl_config *previous, const struct gl_config *next,
                           int64_t last_spray_ms, int64_t now) {
    /* Only OFF -> ON can request this immediate spray. Unknown age at a fresh
     * boot is not proof of an overdue can, so it waits the normal interval. */
    return !previous->enabled && next->enabled && last_spray_ms >= 0 &&
           now >= last_spray_ms && now - last_spray_ms > (int64_t)next->interval_minutes * 60000;
}
bool gl_timer_update(struct gl_timer *t, const struct gl_config *c, int64_t now,
                     uint32_t duration) {
    /* One overdue event, not a loop over missed intervals. Call only when the
     * actuator is idle; otherwise an interval edit could create overlapping work. */
    if (c->enabled && now >= t->next_ms)
        gl_timer_manual(t, c, now, duration);
    return now < t->until_ms;
}
enum gl_button_action gl_button_update(struct gl_button *b, bool pressed, int64_t now) {
    /* Act on release: <3 s sprays, 3..<10 s toggles automatic, >=10 s pairs.
     * Waiting until release prevents a long hold from also firing shorter actions. */
    if (pressed && !b->pressed) {
        b->pressed = true;
        b->held = false;
        b->since_ms = now;
    }
    if (!pressed && b->pressed) {
        b->pressed = false;
        if (b->held) /* Suppressed after lost GPIO edges. */
            return GL_BUTTON_NONE;
        int64_t duration = now - b->since_ms;
        if (duration >= 10000)
            return GL_BUTTON_PAIR;
        return duration >= 3000 ? GL_BUTTON_TOGGLE : GL_BUTTON_MANUAL;
    }
    return GL_BUTTON_NONE;
}
void gl_can_default(struct gl_can *can) {
    *can = (struct gl_can){.capacity = GL_CAN_DEFAULT_CAPACITY};
}
bool gl_can_valid(const struct gl_can *can) {
    return can && can->capacity >= 1 && can->capacity <= GL_CAN_MAX_CAPACITY;
}
void gl_can_spray(struct gl_can *can) {
    /* Count only registered cans and saturate: wrapping would make an exhausted
     * can appear unused. Lifetime saturation is handled by the controller. */
    if (can->tracking && can->used < UINT32_MAX)
        can->used++;
}
bool gl_can_reset(struct gl_can *can, uint32_t token) {
    if (!token || !gl_can_valid(can))
        return false;
    /* A retried reset must not discard sprays that happened since its first ACK. */
    if (can->tracking && can->reset_token == token)
        return true;
    can->used = 0;
    can->tracking = true;
    can->reset_token = token;
    return true;
}
uint32_t gl_can_remaining(const struct gl_can *can) {
    /* Unknown is distinct from empty. Zigbee translates this sentinel to NaN;
     * zero is reserved for a registered can at/beyond its configured capacity. */
    if (!gl_can_valid(can) || !can->tracking)
        return UINT32_MAX;
    return can->used >= can->capacity ? 0 : can->capacity - can->used;
}
uint8_t gl_can_percent(const struct gl_can *can) {
    uint32_t remaining = gl_can_remaining(can);
    if (remaining == UINT32_MAX)
        return 0xff;
    /* Round upward so any estimated remaining use stays above 0%. */
    return (uint8_t)(((uint64_t)remaining * 100 + can->capacity - 1) / can->capacity);
}
bool gl_can_low(const struct gl_can *can) {
    uint32_t remaining = gl_can_remaining(can);
    return remaining != UINT32_MAX && (uint64_t)remaining * 100 <= (uint64_t)can->capacity * 10;
}
void gl_rejoin_reset(struct gl_rejoin_policy *policy) {
    policy->deadline_ms = 0;
    policy->stop_at_ms = 0;
    policy->step = 0;
}
bool gl_rejoin_due(struct gl_rejoin_policy *policy, bool online, bool commissioning, int64_t now_ms,
                   int64_t window_ms) {
    /* Bounded reconnect backoff protects a battery device whose parent/router
     * is absent. Success or physical user interaction resets the policy. */
    static const int64_t gaps[] = {60000, 300000, 900000, 3600000};
    if (online) {
        gl_rejoin_reset(policy);
        return false;
    }
    if (!policy->deadline_ms) {
        policy->stop_at_ms = now_ms + 7200000;
        policy->deadline_ms = now_ms + window_ms + gaps[0];
        return false;
    }
    /* Do not start a window that cannot fit before the two-hour cutoff.
       Leave the expired state latched until a join or physical user retry. */
    if (now_ms >= policy->stop_at_ms || window_ms > policy->stop_at_ms - now_ms)
        return false;
    if (commissioning || now_ms < policy->deadline_ms)
        return false;
    if (policy->step < sizeof(gaps) / sizeof(gaps[0]) - 1)
        policy->step++;
    policy->deadline_ms = now_ms + window_ms + gaps[policy->step];
    return true;
}
void gl_detector_init(struct gl_detector *d, bool level, int64_t now_ms) {
    *d = (struct gl_detector){.level = level, .since_ms = now_ms};
}
bool gl_detector_update(struct gl_detector *d, bool level, int64_t now_ms) {
    /* Qualify HIGH for 12 ms, then require 150 ms LOW before rearming. This
     * optional model rejects noise/repeated edges; current profiles do not wire it. */
    bool counted = false;
    if (d->level && !d->counted && now_ms - d->since_ms >= 12) {
        d->counted = true;
        counted = true;
    }
    if (!d->level && d->counted && now_ms - d->since_ms >= 150)
        d->counted = false;
    if (d->level != level) {
        d->level = level;
        d->since_ms = now_ms;
    }
    return counted;
}
int64_t gl_detector_deadline(const struct gl_detector *d) {
    if (d->level && !d->counted)
        return d->since_ms + 12;
    if (!d->level && d->counted)
        return d->since_ms + 150;
    return -1;
}

void gl_aa_battery_zcl(uint16_t supply_mv, bool usb_powered, unsigned offset_mv,
                       uint8_t *voltage, uint8_t *percentage) {
    *voltage = *percentage = 0xff;
    /* Above the expected fresh two-AA rail, treat the supply as external. */
    if (usb_powered || supply_mv == UINT16_MAX || supply_mv > 3250)
        return;
    uint32_t mv = supply_mv + offset_mv;
    *voltage = (uint8_t)((mv + 50) / 100); /* ZCL battery voltage: 100 mV. */
    /* Heuristic resting-voltage curve, NOT a measured remaining-capacity curve.
       Alkaline pack: 2.0 V empty, 3.2 V fresh; interpolate in half-percent units. */
    static const uint16_t volts[] = {2000, 2200, 2400, 2600, 2800, 3000, 3200};
    static const uint8_t levels[] = {0, 20, 50, 100, 150, 180, 200};
    if (mv <= volts[0]) {
        *percentage = 0;
        return;
    }
    for (unsigned i = 1; i < sizeof(volts) / sizeof(volts[0]); i++) {
        if (mv <= volts[i]) {
            uint32_t span = volts[i] - volts[i - 1];
            *percentage = levels[i - 1] +
                          ((mv - volts[i - 1]) * (levels[i] - levels[i - 1]) + span / 2) / span;
            return;
        }
    }
    *percentage = 200;
}
