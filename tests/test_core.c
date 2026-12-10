#include "app/core.h"
#include "zigbee/native_protocol.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
/* Exercise the real portable models with simulated millisecond inputs. No
 * sleeps or hardware mocks are needed for schedule/button/record invariants. */
static unsigned checks;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(x)) {                                                                                \
            printf("FAIL line %u: %s\n", __LINE__, #x);                                            \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)
static void write_float(uint8_t *p, float value) {
    uint32_t bits;
    memcpy(&bits, &value, 4);
    for (unsigned i = 0; i < 4; i++)
        p[i] = (uint8_t)(bits >> (i * 8));
}
int main(void) {
    uint8_t voltage, percentage;
    gl_aa_battery_zcl(2094, false, 18, &voltage, &percentage);
    CHECK(voltage == 21 && percentage == 11); /* 2.112 V, estimate 5.5%. */
    gl_aa_battery_zcl(2582, false, 18, &voltage, &percentage);
    CHECK(voltage == 26 && percentage == 100);
    gl_aa_battery_zcl(3182, false, 18, &voltage, &percentage);
    CHECK(voltage == 32 && percentage == 200);
    gl_aa_battery_zcl(1800, false, 18, &voltage, &percentage);
    CHECK(percentage == 0);
    gl_aa_battery_zcl(UINT16_MAX, false, 18, &voltage, &percentage);
    CHECK(voltage == 255 && percentage == 255);
    gl_aa_battery_zcl(3000, true, 18, &voltage, &percentage);
    CHECK(voltage == 255 && percentage == 255);
    gl_aa_battery_zcl(3300, false, 18, &voltage, &percentage);
    CHECK(voltage == 255 && percentage == 255);
    gl_aa_battery_zcl(3250, false, 18, &voltage, &percentage);
    CHECK(voltage == 33 && percentage == 200);
    gl_aa_battery_zcl(3251, false, 18, &voltage, &percentage);
    CHECK(voltage == 255 && percentage == 255);
    /* Entire alkaline range stays monotonic and within standard 0..200. */
    unsigned previous = 0;
    for (unsigned mv = 1800; mv <= 3250; mv++) {
        gl_aa_battery_zcl(mv, false, 18, &voltage, &percentage);
        CHECK(percentage >= previous && percentage <= 200);
        previous = percentage;
    }
    struct gl_config c;
    gl_config_default(&c);
    CHECK(c.enabled && c.interval_minutes == 60);
    struct gl_timer t;
    gl_timer_restart(&t, &c, 100);
    CHECK(!gl_timer_update(&t, &c, 3600099, 20000));
    CHECK(gl_timer_update(&t, &c, 3600100, 20000));
    CHECK(gl_timer_update(&t, &c, 3620099, 20000));
    CHECK(!gl_timer_update(&t, &c, 3620100, 20000));
    CHECK(gl_timer_update(&t, &c, 100000000, 20000));
    CHECK(t.next_ms == 103600000);
    CHECK(!gl_timer_update(&t, &c, 100020000, 20000)); /* no catch-up */
    gl_timer_manual(&t, &c, 101000000, 20000);
    CHECK(t.next_ms == 104600000);
    gl_timer_activity(&t, &c, 101015000);
    CHECK(t.next_ms == 104615000);
    c.enabled = false;
    gl_timer_restart(&t, &c, 102000000);
    CHECK(!gl_timer_update(&t, &c, 200000000, 20000));
    gl_timer_manual(&t, &c, 200000000, 20000);
    CHECK(gl_timer_update(&t, &c, 200000001, 20000)); /* deliberate manual while OFF */
    c.enabled = true;
    c.interval_minutes = 1;
    gl_timer_restart(&t, &c, 300000000);
    CHECK(!gl_timer_update(&t, &c, 300059999, 20000));
    CHECK(gl_timer_update(&t, &c, 300060000, 20000));
    c.interval_minutes = 1440;
    struct gl_config off = {.enabled = false, .interval_minutes = 60};
    struct gl_config on = {.enabled = true, .interval_minutes = 60};
    CHECK(!gl_spray_due_on_enable(&off, &on, -1, 7200000));
    CHECK(!gl_spray_due_on_enable(&off, &on, 100, 3600100)); /* strict exceeds */
    CHECK(gl_spray_due_on_enable(&off, &on, 100, 3600101));
    CHECK(!gl_spray_due_on_enable(&on, &on, 100, 7200000)); /* repeated ON */
    CHECK(!gl_spray_due_on_enable(&on, &off, 100, 7200000));
    CHECK(!gl_spray_due_on_enable(&off, &on, 1000, 500)); /* future/invalid age */
    on.interval_minutes = 1;
    CHECK(gl_spray_due_on_enable(&off, &on, 0, 60001));
    on.interval_minutes = 1440;
    CHECK(!gl_spray_due_on_enable(&off, &on, 0, 86400000));
    CHECK(gl_spray_due_on_enable(&off, &on, 0, 86400001));
    CHECK(gl_config_valid(&c));
    c.interval_minutes = 1441;
    CHECK(!gl_config_valid(&c));
    c.interval_minutes = 0;
    CHECK(!gl_config_valid(&c));
    gl_config_default(&c);
    struct gl_button b = {0};
    CHECK(gl_button_update(&b, true, 0) == GL_BUTTON_NONE);
    CHECK(gl_button_update(&b, false, 100) == GL_BUTTON_MANUAL);
    CHECK(gl_button_update(&b, true, 1000) == GL_BUTTON_NONE);
    CHECK(gl_button_update(&b, true, 3999) == GL_BUTTON_NONE);
    CHECK(gl_button_update(&b, true, 4000) == GL_BUTTON_NONE);
    CHECK(gl_button_update(&b, false, 4000) == GL_BUTTON_TOGGLE);
    CHECK(gl_button_update(&b, false, 4001) == GL_BUTTON_NONE);
    CHECK(gl_button_update(&b, true, 5000) == GL_BUTTON_NONE);
    CHECK(gl_button_update(&b, false, 14999) == GL_BUTTON_TOGGLE);
    CHECK(gl_button_update(&b, true, 15000) == GL_BUTTON_NONE);
    CHECK(gl_button_update(&b, true, 25000) == GL_BUTTON_NONE);
    CHECK(gl_button_update(&b, false, 25000) == GL_BUTTON_PAIR);
    CHECK(gl_button_update(&b, false, 25001) == GL_BUTTON_NONE);
    CHECK(gl_button_update(&b, true, 30000) == GL_BUTTON_NONE);
    b.held = true; /* Resynchronized after lost edges: suppress destructive action. */
    CHECK(gl_button_update(&b, false, 45000) == GL_BUTTON_NONE);
    struct gl_can can;
    gl_can_default(&can);
    CHECK(gl_can_percent(&can) == 255);
    CHECK(gl_can_remaining(&can) == UINT32_MAX);
    CHECK(!gl_can_reset(&can, 0));
    CHECK(gl_can_reset(&can, 123));
    CHECK(gl_can_percent(&can) == 100);
    gl_can_spray(&can);
    CHECK(can.used == 1);
    CHECK(gl_can_reset(&can, 123));
    CHECK(can.used == 1); /* retransmission */
    can.used = 2160;
    CHECK(gl_can_low(&can));
    can.used = 2400;
    CHECK(gl_can_percent(&can) == 0);
    can.used = UINT32_MAX;
    gl_can_spray(&can);
    CHECK(can.used == UINT32_MAX);
    c.enabled = false;
    c.interval_minutes = 36;
    uint8_t record[GL_RECORD_BYTES];
    gl_record_encode(&c, 999, &can, record);
    struct gl_config restored;
    struct gl_can restored_can;
    uint32_t count;
    CHECK(gl_record_decode(&restored, &count, &restored_can, record, sizeof(record)));
    CHECK(!restored.enabled && restored.interval_minutes == 36 && count == 999 &&
          restored_can.used == UINT32_MAX && restored_can.reset_token == 123);
    record[10] ^= 1;
    CHECK(!gl_record_decode(&restored, &count, &restored_can, record, sizeof(record)));
    CHECK(count == 999);
    uint8_t legacy[172] = {'A', 'W', 3};
    CHECK(!gl_record_decode(&restored, &count, &restored_can, legacy, sizeof(legacy)));
    CHECK(gl_crc32((const uint8_t *)"123456789", 9) == 0xcbf43926);
    struct gl_native_op op;
    uint8_t request[7] = {0x55, 0, 0x39};
    write_float(request + 3, 36);
    CHECK(!gl_native_write(1, 13, request, 7, &op) && op.kind == GL_NATIVE_INTERVAL &&
          op.value == 36);
    write_float(request + 3, 36.5f);
    CHECK(gl_native_write(1, 13, request, 7, &op) == 0x87);
    write_float(request + 3, NAN);
    CHECK(gl_native_write(1, 13, request, 7, &op) == 0x87);
    write_float(request + 3, INFINITY);
    CHECK(gl_native_write(1, 13, request, 7, &op) == 0x87);
    write_float(request + 3, 0);
    CHECK(gl_native_write(1, 13, request, 7, &op) == 0x87);
    write_float(request + 3, 1441);
    CHECK(gl_native_write(1, 13, request, 7, &op) == 0x87);
    write_float(request + 3, 100000);
    CHECK(!gl_native_write(2, 13, request, 7, &op) && op.kind == GL_NATIVE_CAPACITY);
    CHECK(gl_native_write(2, 13, request, 6, &op) == 0x80);
    uint8_t boolean[] = {0x55, 0, 0x10, 1};
    CHECK(!gl_native_write(2, 16, boolean, 4, &op) && op.kind == GL_NATIVE_MANUAL);
    CHECK(!gl_native_write(3, 16, boolean, 4, &op) && op.kind == GL_NATIVE_RESET);
    boolean[3] = 2;
    CHECK(gl_native_write(3, 16, boolean, 4, &op) == 0x87);
    CHECK(gl_native_write(4, 16, boolean, 4, &op) == 0x86);
    boolean[3] = 1;
    CHECK(!gl_native_write(1, 16, boolean, 4, &op) && op.kind == GL_NATIVE_ENABLE && op.value == 1);
    boolean[3] = 0;
    CHECK(!gl_native_write(1, 16, boolean, 4, &op) && op.kind == GL_NATIVE_ENABLE && op.value == 0);
    boolean[3] = 2;
    CHECK(gl_native_write(1, 16, boolean, 4, &op) == 0x87);
    boolean[3] = 1;
    CHECK(gl_native_write(1, 16, boolean, 3, &op) == 0x80);
    CHECK(gl_native_write(1, 6, boolean, 4, &op) == 0x86); /* Removed On/Off cluster. */
    struct gl_rejoin_policy retry = {0};
    CHECK(!gl_rejoin_due(&retry, false, true, 0, 20000));
    CHECK(!gl_rejoin_due(&retry, false, true, 80000, 20000));
    CHECK(gl_rejoin_due(&retry, false, false, 80000, 20000));
    CHECK(retry.deadline_ms == 400000);
    CHECK(gl_rejoin_due(&retry, false, false, 400000, 20000));
    CHECK(retry.deadline_ms == 1320000);
    CHECK(gl_rejoin_due(&retry, false, false, 1320000, 20000));
    CHECK(retry.deadline_ms == 4940000);
    CHECK(gl_rejoin_due(&retry, false, false, 4940000, 20000));
    CHECK(!gl_rejoin_due(&retry, false, false, 86400000, 20000));
    CHECK(!gl_rejoin_due(&retry, true, false, 86400001, 20000));
    CHECK(retry.stop_at_ms == 0);
    struct gl_detector d;
    gl_detector_init(&d, false, 0);
    CHECK(!gl_detector_update(&d, true, 1));
    CHECK(!gl_detector_update(&d, true, 12));
    CHECK(gl_detector_update(&d, true, 13));
    CHECK(!gl_detector_update(&d, true, 200));
    CHECK(!gl_detector_update(&d, false, 201));
    CHECK(!gl_detector_update(&d, false, 350));
    CHECK(!gl_detector_update(&d, false, 351));
    CHECK(!gl_detector_update(&d, true, 400));
    CHECK(gl_detector_update(&d, true, 412));
    struct gl_action_history history = {0}, unrelated = {0};
    CHECK(!gl_action_seen(&history, 0, 19, 100));
    gl_action_remember(&history, 0, 19, 100);
    CHECK(gl_action_seen(&history, 0, 19, 30100));
    CHECK(!gl_action_seen(&history, 0, 20, 30100));
    CHECK(!gl_action_seen(&history, 1, 19, 30100));
    for (unsigned i = 0; i < 100; i++)
        gl_action_remember(&unrelated, 0, (uint8_t)i, 1000);
    CHECK(gl_action_seen(&history, 0, 19, 30100));
    CHECK(!gl_action_seen(&history, 0, 19, 180100));
    /* OEM trigger: retries coalesce, settings changes cannot truncate HIGH. */
    struct gl_config trigger_cfg = {.interval_minutes = 60, .enabled = true};
    struct gl_timer trigger_timer;
    gl_timer_restart(&trigger_timer, &trigger_cfg, 0);
    CHECK(gl_timer_trigger_once(&trigger_timer, &trigger_cfg, 1000, 200));
    CHECK(trigger_timer.until_ms == 1200);
    CHECK(!gl_timer_trigger_once(&trigger_timer, &trigger_cfg, 1100, 200));
    CHECK(trigger_timer.until_ms == 1200);
    trigger_cfg.enabled = false;
    gl_timer_reconfigure(&trigger_timer, &trigger_cfg, 1150);
    CHECK(trigger_timer.until_ms == 1200);
    CHECK(gl_timer_update(&trigger_timer, &trigger_cfg, 1199, 200));
    CHECK(!gl_timer_update(&trigger_timer, &trigger_cfg, 1200, 200));
    CHECK(gl_timer_trigger_once(&trigger_timer, &trigger_cfg, 1500, 200));
    CHECK(trigger_timer.until_ms == 1700);
    CHECK(trigger_timer.next_ms == 3601500);
    /* Interval edits preserve the origin even before the first known spray. */
    struct gl_config interval_cfg = {.interval_minutes = 60, .enabled = true};
    struct gl_timer interval_timer;
    gl_timer_restart(&interval_timer, &interval_cfg, 1000);
    gl_timer_change_interval(&interval_timer, 60, 58);
    interval_cfg.interval_minutes = 58;
    CHECK(interval_timer.next_ms == 1000 + 58 * 60000);
    CHECK(!gl_timer_update(&interval_timer, &interval_cfg, 1000 + 58 * 60000 - 1, 200));
    CHECK(gl_timer_update(&interval_timer, &interval_cfg, 1000 + 58 * 60000, 200));
    CHECK(!gl_timer_update(&interval_timer, &interval_cfg, 1000 + 58 * 60000 + 200, 200));
    /* Rapid changes cannot keep restarting the countdown. Lengthening waits
       for the new interval from the same origin, not from the last edit. */
    gl_timer_restart(&interval_timer, &interval_cfg, 5000);
    for (unsigned i = 0; i < 100; i++) {
        gl_timer_change_interval(&interval_timer, 58, 60);
        gl_timer_change_interval(&interval_timer, 60, 58);
    }
    CHECK(interval_timer.next_ms == 5000 + 58 * 60000);
    gl_timer_change_interval(&interval_timer, 58, 1440);
    interval_cfg.interval_minutes = 1440;
    CHECK(interval_timer.next_ms == 5000LL + 1440LL * 60000);
    CHECK(!gl_timer_update(&interval_timer, &interval_cfg, 5000 + 58 * 60000, 200));
    /* An overdue shorter interval yields one command, without catch-up. */
    gl_timer_change_interval(&interval_timer, 1440, 1);
    interval_cfg.interval_minutes = 1;
    CHECK(gl_timer_update(&interval_timer, &interval_cfg, 5000 + 58 * 60000, 200));
    CHECK(interval_timer.next_ms == 5000 + 59 * 60000);
    CHECK(!gl_timer_update(&interval_timer, &interval_cfg, 5000 + 58 * 60000 + 200, 200));
    /* OFF remains OFF when its interval is edited while overdue. */
    interval_cfg.enabled = false;
    gl_timer_change_interval(&interval_timer, 1, 2);
    interval_cfg.interval_minutes = 2;
    CHECK(!gl_timer_update(&interval_timer, &interval_cfg, 100000000, 200));
    printf("PASS: %u native interval/protocol checks\n", checks);
    return 0;
}
