#include "zigbee_device.h"
#include "app/controller.h"
#include "app/settings_store.h"
#include "native_protocol.h"
#include "mac_diagnostics.h"
#include "firmware_info.h"
#include <math.h>
#include <hal/nrf_clock.h>
#include <hal/nrf_radio.h>
#include <string.h>
#include <zb_nrf_platform.h>
#include <zb_transceiver.h>
#include <zboss_api.h>
#include <zboss_api_addons.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zigbee/zigbee_app_utils.h>
LOG_MODULE_REGISTER(zigbee, LOG_LEVEL_INF);
/* Stack adapter only: attributes/commissioning/reporting stay on the ZBOSS
 * context. Cross-thread entry points schedule callbacks or read atomics; motor
 * phase timing never depends on a successful network connection or callback. */
static zb_zcl_basic_attrs_ext_t basic;
static zb_uint16_t revision = 1;
static atomic_t last_heartbeat, publish_pending, link_ready;
static bool started;
static atomic_t handler_stage, latest_signal, actual_rx_idle;
static struct gl_rejoin_policy rejoin_policy;
static bool local_pair_pending;
static bool pair_interrupted_expected;
static bool join_guard_armed, join_cancel_pending;
static void watch_join_window(void);
static void extend_fast_poll(zb_uint32_t duration_ms);
static int64_t fast_poll_until_ms;
static atomic_t fast_poll_remaining_ms, incoming_reads, incoming_reports_config, incoming_writes;
static atomic_t last_incoming_ms;
static atomic_t write_response_ok, write_response_failed;
/* BACnet/ZCL units: no units=95, minutes=72, volts=5, seconds=73, percent=98. */
struct analog {
    float value, min, max, resolution;
    zb_uint16_t units;
    zb_uint32_t application_type;
    zb_bool_t out;
    zb_uint8_t flags, reliability;
    zb_char_t description[40];
};
struct binary {
    zb_bool_t value, out;
    zb_uint8_t flags, reliability;
    zb_char_t description[40];
};
static struct analog ao[2], ai[6];
static struct binary bi[3], bo[3];
static zb_uint8_t battery_voltage = 0xff, battery_percent = 0xff;
static zb_uint8_t battery_size = 3, battery_quantity = 2, battery_rated_voltage = 15;
#define RO ZB_ZCL_ATTR_ACCESS_READ_ONLY
#define RW ZB_ZCL_ATTR_ACCESS_READ_WRITE
#define RP (RO | ZB_ZCL_ATTR_ACCESS_REPORTING)
#define WP (RW | ZB_ZCL_ATTR_ACCESS_REPORTING)
/* Attribute sentinel differs from the cluster sentinel (0x0000). */
#define A(id, type, access, ptr) {id, type, access, ZB_ZCL_NON_MANUFACTURER_SPECIFIC, (void *)(ptr)},
#define ANALOG_ATTRS(name, p, access, extra)                                                       \
    static zb_zcl_attr_t name[] = {                                                                \
        A(0x1c, ZB_ZCL_ATTR_TYPE_CHAR_STRING, RO, (p).description)                                 \
            A(0x41, ZB_ZCL_ATTR_TYPE_SINGLE, RO, &(p).max)                                         \
                A(0x45, ZB_ZCL_ATTR_TYPE_SINGLE, RO, &(p).min)                                     \
                    A(0x51, ZB_ZCL_ATTR_TYPE_BOOL, RO, &(p).out)                                   \
                        A(0x55, ZB_ZCL_ATTR_TYPE_SINGLE, access, &(p).value)                       \
                            A(0x67, ZB_ZCL_ATTR_TYPE_8BIT_ENUM, RO, &(p).reliability)              \
                                A(0x6a, ZB_ZCL_ATTR_TYPE_SINGLE, RO, &(p).resolution)              \
                                    A(0x6f, ZB_ZCL_ATTR_TYPE_8BITMAP, RO, &(p).flags)              \
                                        A(0x75, ZB_ZCL_ATTR_TYPE_16BIT_ENUM, RO, &(p).units)       \
                                            extra A(0xfffd, ZB_ZCL_ATTR_TYPE_U16, RO, &revision) ZB_ZCL_FINISH_DECLARE_ATTRIB_LIST;
#define BINARY_ATTRS(name, p, access)                                                              \
    static zb_zcl_attr_t name[] = {                                                                \
        A(0x1c, ZB_ZCL_ATTR_TYPE_CHAR_STRING, RO, (p).description)                                 \
            A(0x51, ZB_ZCL_ATTR_TYPE_BOOL, RO, &(p).out)                                           \
                A(0x55, ZB_ZCL_ATTR_TYPE_BOOL, access, &(p).value)                                 \
                    A(0x67, ZB_ZCL_ATTR_TYPE_8BIT_ENUM, RO, &(p).reliability)                      \
                        A(0x6f, ZB_ZCL_ATTR_TYPE_8BITMAP, RO, &(p).flags)                          \
                            A(0xfffd, ZB_ZCL_ATTR_TYPE_U16, RO, &revision) ZB_ZCL_FINISH_DECLARE_ATTRIB_LIST;
ANALOG_ATTRS(interval_attrs, ao[0], WP, A(0x100, ZB_ZCL_ATTR_TYPE_U32, RO, &ao[0].application_type))
ANALOG_ATTRS(capacity_attrs, ao[1], WP, A(0x100, ZB_ZCL_ATTR_TYPE_U32, RO, &ao[1].application_type))
ANALOG_ATTRS(total_attrs, ai[0], RP,)
ANALOG_ATTRS(used_attrs, ai[1], RP,)
ANALOG_ATTRS(remaining_attrs, ai[2], RP,)
ANALOG_ATTRS(percent_attrs, ai[3], RP,)
ANALOG_ATTRS(supply_attrs, ai[4], RP,)
ANALOG_ATTRS(age_attrs, ai[5], RP,)
BINARY_ATTRS(registered_attrs, bi[0], RP)
BINARY_ATTRS(low_attrs, bi[1], RP)
BINARY_ATTRS(fault_attrs, bi[2], RP)
BINARY_ATTRS(manual_attrs, bo[0], WP)
BINARY_ATTRS(reset_attrs, bo[1], WP)
BINARY_ATTRS(automatic_attrs, bo[2], WP)
static zb_zcl_attr_t battery_attrs[] = {
    A(0x20, ZB_ZCL_ATTR_TYPE_U8, RP, &battery_voltage)
    A(0x21, ZB_ZCL_ATTR_TYPE_U8, RP, &battery_percent)
    A(0x31, ZB_ZCL_ATTR_TYPE_8BIT_ENUM, RO, &battery_size)
    A(0x33, ZB_ZCL_ATTR_TYPE_U8, RO, &battery_quantity)
    A(0x34, ZB_ZCL_ATTR_TYPE_U8, RO, &battery_rated_voltage)
    A(0xfffd, ZB_ZCL_ATTR_TYPE_U16, RO, &revision) ZB_ZCL_FINISH_DECLARE_ATTRIB_LIST;
ZB_ZCL_DECLARE_BASIC_ATTRIB_LIST_EXT(basic_attrs, &basic.zcl_version, &basic.app_version,
                                     &basic.stack_version, &basic.hw_version, basic.mf_name,
                                     basic.model_id, basic.date_code, &basic.power_source,
                                     basic.location_id, &basic.ph_env, basic.sw_ver);
#define CL(id, attrs)                                                                              \
    {id,                                                                                           \
     ZB_ZCL_ARRAY_SIZE(attrs, zb_zcl_attr_t),                                                      \
     attrs,                                                                                        \
     ZB_ZCL_CLUSTER_SERVER_ROLE,                                                                   \
     ZB_ZCL_MANUF_CODE_INVALID,                                                                    \
     NULL}
/* Endpoint/cluster identity is part of the HA integration contract. Keep it
 * stable across OEM/MX1508 builds so existing entities and bindings survive. */
static zb_zcl_cluster_desc_t clusters1[] = {CL(0, basic_attrs), CL(1, battery_attrs), CL(16, automatic_attrs),
                                            CL(13, interval_attrs), CL(12, total_attrs),
                                            CL(15, registered_attrs)};
static zb_zcl_cluster_desc_t clusters2[] = {CL(0, basic_attrs), CL(16, manual_attrs),
                                            CL(13, capacity_attrs), CL(12, used_attrs),
                                            CL(15, low_attrs)};
static zb_zcl_cluster_desc_t clusters3[] = {CL(0, basic_attrs), CL(16, reset_attrs),
                                            CL(12, remaining_attrs), CL(15, fault_attrs)};
static zb_zcl_cluster_desc_t clusters4[] = {CL(0, basic_attrs), CL(12, percent_attrs)};
static zb_zcl_cluster_desc_t clusters5[] = {CL(0, basic_attrs), CL(12, supply_attrs)};
static zb_zcl_cluster_desc_t clusters6[] = {CL(0, basic_attrs), CL(12, age_attrs)};
ZB_DECLARE_SIMPLE_DESC(6, 0);
ZB_DECLARE_SIMPLE_DESC(5, 0);
ZB_DECLARE_SIMPLE_DESC(4, 0);
ZB_DECLARE_SIMPLE_DESC(2, 0);
static ZB_AF_SIMPLE_DESC_TYPE(6, 0) desc1 = {1, 0x0104, 0x0007, 1, 0, 6, 0, {0, 1, 16, 13, 12, 15}};
static ZB_AF_SIMPLE_DESC_TYPE(5, 0) desc2 = {2, 0x0104, 0x0007, 1, 0, 5, 0, {0, 16, 13, 12, 15}};
static ZB_AF_SIMPLE_DESC_TYPE(4, 0) desc3 = {3, 0x0104, 0x0007, 1, 0, 4, 0, {0, 16, 12, 15}};
static ZB_AF_SIMPLE_DESC_TYPE(2, 0) desc4 = {4, 0x0104, 0x000c, 1, 0, 2, 0, {0, 12}};
static ZB_AF_SIMPLE_DESC_TYPE(2, 0) desc5 = {5, 0x0104, 0x000c, 1, 0, 2, 0, {0, 12}};
static ZB_AF_SIMPLE_DESC_TYPE(2, 0) desc6 = {6, 0x0104, 0x000c, 1, 0, 2, 0, {0, 12}};
#define EP(n, reports)                                                                             \
    ZBOSS_DEVICE_DECLARE_REPORTING_CTX(reporting##n, reports);                                     \
    ZB_AF_DECLARE_ENDPOINT_DESC(                                                                   \
        endpoint##n, n, 0x0104, 0, NULL, ZB_ZCL_ARRAY_SIZE(clusters##n, zb_zcl_cluster_desc_t),    \
        clusters##n, (zb_af_simple_desc_1_1_t *)&desc##n, reports, reporting##n, 0, NULL);
EP(1, 6)
EP(2, 4)
EP(3, 3)
EP(4, 1)
EP(5, 1) EP(6, 1) static zb_af_endpoint_desc_t *endpoints[] = {&endpoint1, &endpoint2, &endpoint3,
                                                               &endpoint4, &endpoint5, &endpoint6};
ZBOSS_DECLARE_DEVICE_CTX(device_ctx, endpoints, 6);
/* Pause SDK automatic reports too: skipping refresh() alone does not stop
   reports restored from NVRAM or already queued by the reporting engine. */
static zb_uint8_t paused_reports[6];
static atomic_t unavailable_count;
static int64_t unavailable_log_after;
static void pause_reporting(void) {
    for (unsigned ep = 0; ep < 6; ep++) {
        zb_af_endpoint_desc_t *endpoint = endpoints[ep];
        for (unsigned i = 0; i < endpoint->rep_info_count; i++) {
            zb_zcl_reporting_info_t *r = &endpoint->reporting_info[i];
            if (r->direction == ZB_ZCL_CONFIGURE_REPORTING_SEND_REPORT &&
                ZB_ZCL_GET_REPORTING_FLAG(r, ZB_ZCL_REPORTING_SLOT_BUSY)) {
                /* Restored reporting records must reference a current attribute.
                   Reject invalid SDK records without touching network credentials. */
                if (!zb_zcl_get_attr_desc_manuf_a(r->ep, r->cluster_id, r->cluster_role,
                                                 r->attr_id, r->manuf_code)) {
                    ZB_ZCL_CLR_ALL_REPORTING_FLAGS(r);
                    paused_reports[ep] &= ~BIT(i);
                    continue;
                }
                if (ZB_ZCL_GET_REPORTING_FLAG(r, ZB_ZCL_REPORTING_STOP))
                    continue;
                if (zb_zcl_stop_attr_reporting_manuf(r->ep, r->cluster_id, r->cluster_role,
                                                    r->attr_id, r->manuf_code) == RET_OK)
                    paused_reports[ep] |= BIT(i);
            }
        }
    }
}
static void resume_reporting(void) {
    for (unsigned ep = 0; ep < 6; ep++) {
        zb_af_endpoint_desc_t *endpoint = endpoints[ep];
        for (unsigned i = 0; i < endpoint->rep_info_count; i++) {
            if (!(paused_reports[ep] & BIT(i)))
                continue;
            zb_zcl_reporting_info_t *r = &endpoint->reporting_info[i];
            if (ZB_ZCL_GET_REPORTING_FLAG(r, ZB_ZCL_REPORTING_SLOT_BUSY) &&
                zb_zcl_start_attr_reporting_manuf(r->ep, r->cluster_id, r->cluster_role,
                                                 r->attr_id, r->manuf_code) == RET_OK)
                zb_zcl_update_reporting_info(r); /* Restart min/max timer without an NVRAM write. */
        }
        paused_reports[ep] = 0;
    }
    zb_zcl_adjust_reporting_timer(0);
}
static void set_value(unsigned ep, unsigned cluster, unsigned attr, void *value) {
    zb_zcl_status_t status = zb_zcl_set_attr_val(ep, cluster, ZB_ZCL_CLUSTER_SERVER_ROLE,
                                                attr, value, ZB_FALSE);
    if (status != ZB_ZCL_STATUS_SUCCESS)
        LOG_ERR("Attribute update failed: ep=%u cluster=0x%04x attr=0x%04x status=0x%02x",
                ep, cluster, attr, (unsigned)status);
}
static void refresh(zb_uint8_t unused) {
    /* Copy application state once, then release its mutex before SDK updates.
     * Attribute writes below allow the normal SDK reporting engine to detect
     * changes; this function does not issue a radio report for every value. */
    ARG_UNUSED(unused);
    struct gl_snapshot s;
    gl_controller_snapshot(&s);
    zb_uint8_t voltage, percentage;
    if (IS_ENABLED(CONFIG_GLADE_SHARED_AA_SUPPLY))
        gl_aa_battery_zcl(s.battery_mv, s.usb_powered, CONFIG_GLADE_AA_VOLTAGE_OFFSET_MV,
                          &voltage, &percentage);
    else
        voltage = percentage = 0xff; /* Separate OEM AA pack is not measured by NRF VDD. */
    set_value(1, 1, 0x20, &voltage);
    set_value(1, 1, 0x21, &percentage);
    zb_bool_t on = s.config.enabled;
    set_value(1, 16, 0x55, &on);
    float value = s.config.interval_minutes;
    set_value(1, 13, 0x55, &value);
    value = s.can.capacity;
    set_value(2, 13, 0x55, &value);
    /* NaN represents unavailable estimates rather than misleading zeroes.
     * Array order deliberately matches Analog Input endpoints 1 through 6. */
    float values[] = {s.spray_count,
                      s.can.used,
                      s.can.tracking ? (float)gl_can_remaining(&s.can) : __builtin_nanf(""),
                      s.can.tracking ? (float)gl_can_percent(&s.can) : __builtin_nanf(""),
                      s.battery_mv == UINT16_MAX ? __builtin_nanf("") : s.battery_mv / 1000.0f,
                      s.last_spray_ms < 0 ? __builtin_nanf("")
                                          : (float)((k_uptime_get() - s.last_spray_ms) / 60000)};
    for (unsigned i = 0; i < 6; i++)
        set_value(i + 1, 12, 0x55, &values[i]);
    zb_bool_t binary[] = {s.can.tracking, gl_can_low(&s.can), s.storage_fault};
    for (unsigned i = 0; i < 3; i++)
        set_value(i + 1, 15, 0x55, &binary[i]);
    zb_bool_t manual = s.manual_active, reset = s.reset_active;
    set_value(2, 16, 0x55, &manual);
    set_value(3, 16, 0x55, &reset);
    atomic_clear(&publish_pending);
}
/* Independent histories: manual activity cannot evict a recent can reset. */
static struct gl_action_history action_history[2];
static struct gl_action_history *history(const zb_zcl_parsed_hdr_t *h) {
    return &action_history[h->addr_data.common_data.dst_endpoint == 3];
}
static bool duplicate(const zb_zcl_parsed_hdr_t *h) {
    return gl_action_seen(history(h), h->addr_data.common_data.source.u.short_addr, h->seq_number,
                          k_uptime_get());
}
static void remember(const zb_zcl_parsed_hdr_t *h) {
    gl_action_remember(history(h), h->addr_data.common_data.source.u.short_addr, h->seq_number,
                       k_uptime_get());
}
static uint8_t execute(const struct gl_native_op *op, const zb_zcl_parsed_hdr_t *h) {
    /* Idempotent settings can be reapplied, but manual/reset actions need replay
     * protection. Remember only accepted actions so a rejected request can retry. */
    int rc;
    switch (op->kind) {
    case GL_NATIVE_ENABLE:
        rc = gl_controller_set_enabled(op->value);
        break;
    case GL_NATIVE_INTERVAL:
        rc = gl_controller_set_interval(op->value);
        break;
    case GL_NATIVE_CAPACITY:
        rc = gl_controller_can_capacity(op->value);
        break;
    case GL_NATIVE_MANUAL:
        if (op->value && duplicate(h))
            return 0;
        rc = gl_controller_manual(op->value);
        if (!rc && op->value)
            remember(h);
        break;
    case GL_NATIVE_RESET:
        if (duplicate(h))
            return 0;
        rc = gl_controller_can_reset(op->value);
        if (!rc)
            remember(h);
        break;
    default:
        return 0x86;
    }
    return rc ? 0x01 : 0;
}
/* Replay metadata for identity/capability interview and cluster configuration.
   Each field has its own standard report: ZHA 2.3's premature number callback
   can abort decoding one frame, so it must not discard every remaining field.
   Health/present-value reads do not trigger replay. No offline/idle timer. */
/* One global in-flight field. Buffer pressure must not truncate discovery metadata. */
static struct metadata_target {
    zb_uint8_t source_ep, cluster;
    zb_uint16_t address;
    zb_uint8_t endpoint, field, attempts;
    bool active;
} metadata_targets[] = {
    {.source_ep=1, .cluster=13}, {.source_ep=2, .cluster=13},
    {.source_ep=1, .cluster=16}, {.source_ep=2, .cluster=16}, {.source_ep=3, .cluster=16},
    {.source_ep=1, .cluster=15}, {.source_ep=2, .cluster=15}, {.source_ep=3, .cluster=15},
    {.source_ep=1, .cluster=12}, {.source_ep=2, .cluster=12}, {.source_ep=3, .cluster=12},
    {.source_ep=4, .cluster=12}, {.source_ep=5, .cluster=12}, {.source_ep=6, .cluster=12},
    {.source_ep=1, .cluster=0},
};
static bool metadata_busy;
static bool metadata_waiting;
static zb_uint32_t metadata_epoch, metadata_work_epoch;
static zb_uint16_t metadata_inflight;
static void metadata_next(zb_uint8_t unused);
static void metadata_schedule(void) {
    if (ZB_SCHEDULE_APP_ALARM(metadata_next, 0,
            ZB_MILLISECONDS_TO_BEACON_INTERVAL(100)) != RET_OK)
        metadata_busy = false;
}
static void metadata_result(zb_ret_t status) {
    /* A field advances on final transmit completion, not buffer submission.
     * Epochs separate old-network callbacks from a newly started interview. */
    metadata_waiting = false;
    if (metadata_work_epoch != metadata_epoch) {
        metadata_schedule(); /* Old network completion must not advance a new field. */
        return;
    }
    struct metadata_target *target = &metadata_targets[metadata_inflight];
    unsigned count = target->cluster == 0 || target->cluster == 12 ? 4 :
                     (target->cluster == 13 ? 7 : 2);
    if (status != RET_OK) {
        LOG_WRN("Metadata send failed: ep=%u cluster=0x%04x field=%u status=%d",
                target->source_ep, target->cluster, target->field, (int)status);
        if (++target->attempts >= 3)
            target->active = false;
    } else {
        target->attempts = 0;
        if (++target->field == count)
            target->active = false;
    }
    metadata_schedule();
}
static void metadata_sent(zb_uint8_t buf) {
    zb_zcl_command_send_status_t *result = ZB_BUF_GET_PARAM(buf, zb_zcl_command_send_status_t);
    zb_ret_t status = result->status;
    zb_buf_free(buf);
    /* Only this completion releases the queue for the next field. RET_OK at
       submission is not a transmission result. SDK retries finish first. */
    metadata_result(status);
}
static void metadata_send(zb_uint8_t out, zb_uint16_t index) {
    struct metadata_target *target = &metadata_targets[index];
    if (metadata_work_epoch != metadata_epoch || !atomic_get(&link_ready)) {
        metadata_waiting = false;
        zb_buf_free(out);
        if (metadata_work_epoch != metadata_epoch)
            metadata_schedule();
        else
            metadata_next(0);
        return;
    }
    const unsigned analog_ids[] = {0x45, 0x41, 0x6a, 0x55, 0x75, 0x1c, 0x100};
    const unsigned input_ids[] = {0x1c, 0x75, 0x6a, 0x55};
    const unsigned binary_ids[] = {0x1c, 0x55};
    const unsigned basic_ids[] = {0x4000, 0x06, 0x01, 0x03};
    unsigned attr = (target->cluster == 0 ? basic_ids : (target->cluster == 13 ? analog_ids :
                    (target->cluster == 12 ? input_ids : binary_ids)))[target->field];
    zb_zcl_attr_t *desc = zb_zcl_get_attr_desc_a(target->source_ep, target->cluster,
                                               ZB_ZCL_CLUSTER_SERVER_ROLE, attr);
    if (!desc) {
        metadata_waiting = false;
        zb_buf_free(out);
        target->active = false;
        metadata_schedule();
        return;
    }
    zb_uint8_t *ptr = ZB_ZCL_START_PACKET(out);
    ZB_ZCL_PACKET_PUT_DATA8(ptr, 0x18);
    ZB_ZCL_PACKET_PUT_DATA8(ptr, ZB_ZCL_GET_SEQ_NUM());
    ZB_ZCL_PACKET_PUT_DATA8(ptr, 0x0a);
    ZB_ZCL_PACKET_PUT_DATA16_VAL(ptr, attr);
    ZB_ZCL_PACKET_PUT_DATA8(ptr, desc->type);
    if (desc->type == ZB_ZCL_ATTR_TYPE_CHAR_STRING) {
        const zb_uint8_t *str = desc->data_p;
        ZB_ZCL_PACKET_PUT_DATA_N(ptr, str, (unsigned)str[0] + 1);
    } else {
        ZB_ZCL_PACKET_PUT_DATA_N(ptr, desc->data_p,
                               zb_zcl_get_attribute_size(desc->type, desc->data_p));
    }
    zb_addr_u destination;
    destination.addr_short = target->address;
    metadata_inflight = index;
    zb_ret_t rc = zb_zcl_finish_and_send_packet(
        out, ptr, &destination, ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
        target->endpoint, target->source_ep, 0x0104, target->cluster, metadata_sent);
    if (rc != RET_OK) {
        zb_buf_free(out);
        metadata_result(rc);
    }
    /* Success transfers ownership to SDK, which returns it to metadata_sent.
       Do not enqueue another field while this one awaits confirmation. */
}
static void metadata_next(zb_uint8_t unused) {
    ARG_UNUSED(unused);
    if (!atomic_get(&link_ready)) {
        /* ZCL reads can precede STEERING success. Retain their requested
           metadata without scheduling/radio traffic; join completion resumes it.
           Explicit reset invalidates the old network's requests separately. */
        metadata_busy = metadata_waiting;
        return;
    }
    for (unsigned i=0; i<ARRAY_SIZE(metadata_targets); i++) {
        struct metadata_target *target = &metadata_targets[i];
        if (!target->active)
            continue;
        metadata_busy = true;
        metadata_waiting = true;
        metadata_work_epoch = metadata_epoch;
        if (zb_buf_get_out_delayed_ext(metadata_send, i, 0) != RET_OK) {
            metadata_waiting = false;
            if (++target->attempts >= 3)
                target->active = false;
            metadata_schedule();
        }
        return;
    }
    metadata_busy = false;
}
static void metadata_reset(void) {
    (void)ZB_SCHEDULE_APP_ALARM_CANCEL(metadata_next, 0);
    ++metadata_epoch;
    for (unsigned i = 0; i < ARRAY_SIZE(metadata_targets); i++)
        metadata_targets[i].active = false;
    /* SDK owns any allocated/pending buffer. Let its callback release the
       barrier; never recycle it or overlap it with a new network's send. */
    metadata_busy = metadata_waiting;
}
static void bootstrap_metadata(const zb_zcl_parsed_hdr_t *h, enum gl_metadata_scope scope) {
    if (scope == GL_METADATA_NONE ||
        h->addr_data.common_data.source.addr_type != ZB_ZCL_ADDR_TYPE_SHORT)
        return;
    for (unsigned i=0; i<ARRAY_SIZE(metadata_targets); i++) {
        struct metadata_target *target = &metadata_targets[i];
        if (scope != GL_METADATA_DISCOVERY &&
            (h->cluster_id != target->cluster ||
             (h->cluster_id != 0 && h->addr_data.common_data.dst_endpoint != target->source_ep)))
            continue;
        if (target->active)
            continue;
        target->address = h->addr_data.common_data.source.u.short_addr;
        target->endpoint = h->addr_data.common_data.src_endpoint;
        target->field = target->attempts = 0;
        target->active = true;
    }
    if (!metadata_busy)
        metadata_next(0);
}
static bool metadata_request(const zb_zcl_parsed_hdr_t *h, const uint8_t *data, size_t len) {
    if (!h->is_common_command)
        return false;
    enum gl_metadata_scope scope = gl_native_metadata_scope(h->cluster_id, h->cmd_id, data, len);
    /* Health/state reads retain SDK transaction polling but do not start
       a sixty-second application window or unsolicited discovery reports. */
    if (scope != GL_METADATA_NONE || h->cmd_id == ZB_ZCL_CMD_CONFIG_REPORT ||
        h->cmd_id == ZB_ZCL_CMD_WRITE_ATTRIB)
        extend_fast_poll(CONFIG_GLADE_INTERACTIVE_POLL_MS);
    if (scope == GL_METADATA_NONE)
        return false;
    bootstrap_metadata(h, scope);
    return true;
}
static void write_response_sent(zb_uint8_t buf) {
    zb_zcl_command_send_status_t *result =
        ZB_BUF_GET_PARAM(buf, zb_zcl_command_send_status_t);
    if (result->status == RET_OK)
        atomic_inc(&write_response_ok);
    else {
        atomic_inc(&write_response_failed);
        LOG_WRN("Write response delivery failed: status=%d", (int)result->status);
    }
    /* No resend: a manual/new-can action has already been accepted. */
    zb_buf_free(buf);
}
static zb_uint8_t endpoint_handler(zb_uint8_t buf) {
    /* Copy the parsed header before reusing this same SDK buffer for a reply.
     * Its parameter/payload storage is not a stable application-owned object. */
    zb_zcl_parsed_hdr_t h = *ZB_BUF_GET_PARAM(buf, zb_zcl_parsed_hdr_t);
    unsigned ep = h.addr_data.common_data.dst_endpoint;
    if (IS_ENABLED(CONFIG_LOG))
        LOG_INF("Incoming ZCL: ep=%u cluster=0x%04x cmd=0x%02x common=%u manuf=%u direction=%u",
                ep, h.cluster_id, h.cmd_id, h.is_common_command, h.is_manuf_specific,
                h.cmd_direction);
    if (h.is_manuf_specific || h.cmd_direction != ZB_ZCL_FRAME_DIRECTION_TO_SRV)
        return ZB_FALSE;
    atomic_set(&last_incoming_ms, (atomic_val_t)k_uptime_get_32());
    if (h.is_common_command && h.cmd_id == ZB_ZCL_CMD_READ_ATTRIB)
        atomic_inc(&incoming_reads);
    if (h.is_common_command && h.cmd_id == ZB_ZCL_CMD_CONFIG_REPORT)
        atomic_inc(&incoming_reports_config);
    if (h.is_common_command && h.cmd_id == ZB_ZCL_CMD_WRITE_ATTRIB)
        atomic_inc(&incoming_writes);
    /* Discovery/read handling remains with the SDK. Metadata scheduling primes
     * native HA capabilities without stealing the original request buffer. */
    if (metadata_request(&h, zb_buf_begin(buf), zb_buf_len(buf))) {
        return ZB_FALSE;
    }
    struct gl_native_op op;
    uint8_t status;
    if (!h.is_common_command || h.cmd_id != ZB_ZCL_CMD_WRITE_ATTRIB)
        return ZB_FALSE;
    if (h.cluster_id != 13 && h.cluster_id != 16)
        return ZB_FALSE;
    const uint8_t *data = zb_buf_begin(buf);
    size_t len = zb_buf_len(buf);
    uint16_t attr = len >= 2 ? (uint16_t)(data[0] | (data[1] << 8)) : 0xffff;
    /* Validate the entire payload before calling application code. Once an
     * action is accepted, a failed response delivery must not execute it again. */
    status = gl_native_write(ep, h.cluster_id, data, len, &op);
    if (!status)
        status = execute(&op, &h);
    LOG_INF("Native write: ep=%u cluster=0x%04x attr=0x%04x status=0x%02x",
            ep, h.cluster_id, attr, status);
    refresh(0);
    zb_uint8_t *cmd_ptr;
    ZB_ZCL_GENERAL_INIT_WRITE_ATTR_RESP(buf, cmd_ptr, h.seq_number);
    ZB_ZCL_PACKET_PUT_DATA8(cmd_ptr, status);
    if (status)
        ZB_ZCL_PACKET_PUT_DATA16_VAL(cmd_ptr, attr);
    zb_addr_u destination;
    destination.addr_short = h.addr_data.common_data.source.u.short_addr;
    zb_ret_t rc = zb_zcl_finish_and_send_packet(
        buf, cmd_ptr, &destination, ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
        h.addr_data.common_data.src_endpoint, ep, 0x0104, h.cluster_id, write_response_sent);
    if (rc != RET_OK)
        zb_buf_free(buf);
    extend_fast_poll(CONFIG_GLADE_INTERACTIVE_POLL_MS);
    return ZB_TRUE;
}
/* Configure both parent keepalive and PIM after every successful join: their
   startup values can be reset by network restoration. Retry polls after an ACK
   with pending data when the parent's first delivery does not arrive. */
static void poll_readback(zb_uint8_t buf) {
    zb_zdo_pim_get_long_poll_interval_resp_t *response =
        ZB_BUF_GET_PARAM(buf, zb_zdo_pim_get_long_poll_interval_resp_t);
    LOG_INF("Polling actual: long=%u ms parent=0x%04x awake=%u",
            (unsigned)response->interval, (unsigned)zb_nwk_get_parent(),
            (unsigned)IS_ENABLED(CONFIG_GLADE_AWAKE_DIAGNOSTIC));
    zb_buf_free(buf);
}
static void poll_readback_request(zb_uint8_t buf) {
    if (!atomic_get(&link_ready)) {
        zb_buf_free(buf);
        return;
    }
    zb_zdo_pim_get_long_poll_interval_req(buf, poll_readback);
}
/* Explicitly finite fast-poll hold, extended by protocol traffic but never
   shortened by a read during the initial interview window. Radio remains sleepy. */
static void fast_poll_expired(zb_uint8_t unused) {
    ARG_UNUSED(unused);
    int64_t remaining = fast_poll_until_ms - k_uptime_get();
    if (remaining > 0) {
        (void)ZB_SCHEDULE_APP_ALARM(fast_poll_expired, 0,
                         ZB_MILLISECONDS_TO_BEACON_INTERVAL(remaining));
        return;
    }
    fast_poll_until_ms = 0;
    atomic_clear(&fast_poll_remaining_ms);
    zb_zdo_pim_turbo_poll_continuous_leave(0);
    zb_zdo_pim_set_long_poll_interval(CONFIG_GLADE_LONG_POLL_MS);
    zb_set_keepalive_timeout(ZB_MILLISECONDS_TO_BEACON_INTERVAL(CONFIG_GLADE_LONG_POLL_MS));
    LOG_INF("Initial/interaction fast-poll window ended; idle poll %u ms",
            CONFIG_GLADE_LONG_POLL_MS);
}
static void extend_fast_poll(zb_uint32_t duration_ms) {
    if (!atomic_get(&link_ready))
        return;
    int64_t now = k_uptime_get();
    bool extended = now + duration_ms > fast_poll_until_ms;
    if (extended)
        fast_poll_until_ms = now + duration_ms;
    zb_uint32_t remaining = (zb_uint32_t)(fast_poll_until_ms - now);
    atomic_set(&fast_poll_remaining_ms, remaining);
    /* Turbo polling is adaptive, so its timeout alone does not bound the
       interval. Cap its long-poll ceiling while configuration is in progress. */
    zb_zdo_pim_set_long_poll_interval(CONFIG_GLADE_ACTIVE_POLL_MS);
    zb_set_keepalive_timeout(ZB_MILLISECONDS_TO_BEACON_INTERVAL(CONFIG_GLADE_ACTIVE_POLL_MS));
    zb_zdo_pim_start_turbo_poll_continuous(remaining);
    (void)ZB_SCHEDULE_APP_ALARM_CANCEL(fast_poll_expired, 0);
    if (ZB_SCHEDULE_APP_ALARM(fast_poll_expired, 0,
                     ZB_MILLISECONDS_TO_BEACON_INTERVAL(remaining)) != RET_OK)
        LOG_WRN("Unable to schedule fast-poll expiry; heartbeat will restore idle polling");
    if (extended)
        LOG_INF("Fast-poll window: %u ms remaining, ceiling=%u ms (sleepy receiver)",
                remaining, CONFIG_GLADE_ACTIVE_POLL_MS);
}
/* Network restoration can restore RxOnWhenIdle from a prior awake diagnostic.
   Select the application's policy again at lifecycle boundaries, before polling
   and before a factory-new pairing so the parent learns the intended capability. */
static void apply_receiver_policy(void) {
    zb_bool_t desired = IS_ENABLED(CONFIG_GLADE_AWAKE_DIAGNOSTIC) ? ZB_TRUE : ZB_FALSE;
    zb_bool_t before = zb_get_rx_on_when_idle();
    zb_set_rx_on_when_idle(desired);
    zb_bool_t after = zb_get_rx_on_when_idle();
    atomic_set(&actual_rx_idle, after);
    LOG_INF("Receiver policy: restored=%u selected=%u actual=%u",
            (unsigned)before, (unsigned)desired, (unsigned)after);
}
static void configure_parent_polling(void) {
    apply_receiver_policy();
    zb_set_keepalive_timeout(ZB_MILLISECONDS_TO_BEACON_INTERVAL(CONFIG_GLADE_LONG_POLL_MS));
    zb_zdo_pim_set_long_poll_interval(CONFIG_GLADE_LONG_POLL_MS);
    zb_zdo_pim_permit_turbo_poll(ZB_TRUE);
    zb_zdo_pim_toggle_turbo_poll_retry_feature(ZB_TRUE);
    extend_fast_poll(CONFIG_GLADE_JOIN_POLL_MS);
    if (IS_ENABLED(CONFIG_LOG) &&
        zb_buf_get_out_delayed(poll_readback_request) != RET_OK)
        LOG_WRN("Unable to request polling readback");
}
static void log_network_status(void) {
    if (IS_ENABLED(CONFIG_LOG)) {
        zb_ieee_addr_t ieee;
        char ieee_text[17];
        zb_get_long_address(ieee);
        if (ieee_addr_to_str(ieee_text, sizeof(ieee_text), ieee) < 0)
            strcpy(ieee_text, "unknown");
        LOG_INF("Network: joined=%u IEEE=%s NWK=0x%04x PAN=0x%04x channel=%u parent=0x%04x awake=%u",
                (unsigned)ZB_JOINED(), ieee_text, (unsigned)zb_get_short_address(),
                (unsigned)zb_get_pan_id(), (unsigned)zb_get_current_channel(),
                ZB_JOINED() ? (unsigned)zb_nwk_get_parent() : 0xffff,
                (unsigned)IS_ENABLED(CONFIG_GLADE_AWAKE_DIAGNOSTIC));
    }
}
/* The SDK retry timeout stops future attempts, but does not cancel the active
   radio scan. Use its supported asynchronous cancellation and await its signal;
   never force the radio off while a MAC operation is still running. */
static void join_window_expired(zb_uint8_t unused) {
    ARG_UNUSED(unused);
    join_guard_armed = false;
    if (atomic_get(&link_ready) || !zigbee_network_join_commissioning_active())
        return;
    if (join_cancel_pending)
        return;
    zb_uint8_t out = zb_buf_get_out();
    if (!out) {
        join_guard_armed = ZB_SCHEDULE_APP_ALARM(join_window_expired, 0,
                             ZB_MILLISECONDS_TO_BEACON_INTERVAL(100)) == RET_OK;
        return;
    }
    join_cancel_pending = true;
    LOG_INF("%u ms join window expired: requesting scan cancellation",
            CONFIG_ZIGBEE_DEV_REJOIN_TIMEOUT_MS);
    bdb_cancel_joining(out); /* Buffer ownership passes to the SDK signal path. */
}
static void watch_join_window(void) {
    bool active = !atomic_get(&link_ready) && zigbee_network_join_commissioning_active();
    if (!active) {
        if (join_guard_armed)
            (void)ZB_SCHEDULE_APP_ALARM_CANCEL(join_window_expired, 0);
        join_guard_armed = false;
        return;
    }
    if (!join_guard_armed && !join_cancel_pending) {
        join_guard_armed = ZB_SCHEDULE_APP_ALARM(join_window_expired, 0,
                              ZB_MILLISECONDS_TO_BEACON_INTERVAL(
                                  CONFIG_ZIGBEE_DEV_REJOIN_TIMEOUT_MS)) == RET_OK;
        if (!join_guard_armed)
            LOG_WRN("Unable to arm offline join window guard");
        else
            LOG_INF("Join scan window: %u ms", CONFIG_ZIGBEE_DEV_REJOIN_TIMEOUT_MS);
    }
}
/* A BDB failure can leave NWK joined without a usable commissioned link.
   The SDK user-input helper refuses to restart in that state. Start tracked
   steering directly, preserving credentials, and use the same scan guard. */
static void request_reconnect(void) {
    if (atomic_get(&link_ready) || local_pair_pending ||
        zigbee_network_join_commissioning_active())
        return;
    if (!ZB_JOINED()) {
        user_input_indicate();
        return;
    }
    zigbee_network_rejoin_abort();
    zigbee_network_join_commissioning_set_active(true);
    if (!bdb_start_top_level_commissioning(ZB_BDB_NETWORK_STEERING)) {
        zigbee_network_join_commissioning_set_active(false);
        LOG_WRN("Unable to restart partially commissioned link; retry on next window");
    }
    watch_join_window();
}
static void heartbeat(zb_uint8_t unused) {
    /* Stack liveness, not connectivity: an offline but responsive stack should
     * keep the system alive while bounded reconnect/backoff does its work. */
    ARG_UNUSED(unused);
    int64_t now = k_uptime_get();
    /* Fallback if the expiry alarm could not be allocated; also cancel any
       remaining alarm so a delayed callback cannot end a later window. */
    if (fast_poll_until_ms && now >= fast_poll_until_ms) {
        (void)ZB_SCHEDULE_APP_ALARM_CANCEL(fast_poll_expired, 0);
        fast_poll_expired(0);
    }
    if (gl_rejoin_due(&rejoin_policy, atomic_get(&link_ready) != 0,
                      zigbee_network_join_commissioning_active(), now,
                      CONFIG_ZIGBEE_DEV_REJOIN_TIMEOUT_MS)) {
        LOG_INF("Offline reconnect window; backoff step %u", rejoin_policy.step);
        request_reconnect();
    }
    atomic_set(&last_heartbeat, (atomic_val_t)k_uptime_get_32());
    atomic_set(&actual_rx_idle, zb_get_rx_on_when_idle());
    atomic_set(&fast_poll_remaining_ms, MAX(0, fast_poll_until_ms - now));
    log_network_status();
    LOG_INF("Metadata queue: busy=%u waiting=%u epoch=%u work_epoch=%u",
            (unsigned)metadata_busy, (unsigned)metadata_waiting,
            (unsigned)metadata_epoch, (unsigned)metadata_work_epoch);
    watch_join_window();
    if (atomic_get(&link_ready)) {
        refresh(0);
        if (IS_ENABLED(CONFIG_LOG) && zb_buf_get_out_delayed(poll_readback_request) != RET_OK)
            LOG_WRN("Unable to request periodic polling readback");
    }
    ZB_SCHEDULE_APP_ALARM(heartbeat, 0, ZB_MILLISECONDS_TO_BEACON_INTERVAL(30000));
}
static bool consume_pair_interruption(zb_zdo_app_signal_type_t sig, zb_ret_t status) {
    if (!pair_interrupted_expected || status != RET_INTERRUPTED ||
        (sig != ZB_BDB_SIGNAL_STEERING && sig != ZB_BDB_SIGNAL_TC_REJOIN_DONE))
        return false;
    pair_interrupted_expected = false;
    return true;
}
void zboss_signal_handler(zb_uint8_t buf) {
    zb_zdo_app_signal_hdr_t *signal_header;
    zb_zdo_app_signal_type_t sig = zb_get_app_signal(buf, &signal_header);
    zb_ret_t status = ZB_GET_APP_SIGNAL_STATUS(buf);
    atomic_set(&latest_signal, sig);
    atomic_set(&handler_stage, 1);
    if (consume_pair_interruption(sig, status)) {
        LOG_INF("Previous join attempt interrupted by local reset; keeping fresh pairing state");
        zb_buf_free(buf);
        atomic_set(&handler_stage, 0);
        return;
    }
    if (sig == ZB_ZDO_SIGNAL_LEAVE && status == RET_OK)
        metadata_reset();
    if (sig == ZB_ZDO_SIGNAL_LEAVE || sig == ZB_NWK_SIGNAL_NO_ACTIVE_LINKS_LEFT ||
        (status != RET_OK && (sig == ZB_BDB_SIGNAL_DEVICE_REBOOT || sig == ZB_BDB_SIGNAL_STEERING ||
                              sig == ZB_BDB_SIGNAL_TC_REJOIN_DONE)))
        atomic_clear(&link_ready);
    if (sig == ZB_ZDO_DEVICE_UNAVAILABLE) {
        zb_zdo_device_unavailable_params_t *p = ZB_ZDO_SIGNAL_GET_PARAMS(
            signal_header, zb_zdo_device_unavailable_params_t);
        atomic_inc(&unavailable_count);
        if (!atomic_get(&link_ready) || (p->short_addr == 0x0000 && !ZB_JOINED())) {
            atomic_clear(&link_ready);
            pause_reporting();
        }
        int64_t now = k_uptime_get();
        if (now >= unavailable_log_after) {
            LOG_WRN("Delivery unavailable: target=0x%04x count=%u link=%u joined=%u",
                    p->short_addr, (unsigned)atomic_get(&unavailable_count),
                    (unsigned)atomic_get(&link_ready), (unsigned)ZB_JOINED());
            unavailable_log_after = now + 30000;
        }
        /* SDK has no handler for this event; its default case logs every
           failure and runs the rejoin pump. Neither is needed per packet. */
        watch_join_window();
        zb_buf_free(buf);
        atomic_set(&handler_stage, 0);
        return;
    }
    if (!atomic_get(&link_ready))
        pause_reporting();
    /* Sleep-ready events can occur every second. Logging each one wakes the
       logging thread and obscures commissioning failures on the USB console. */
    if (sig != ZB_COMMON_SIGNAL_CAN_SLEEP)
        LOG_INF("Zigbee signal %u status %d", (unsigned)sig, (int)status);
    /* CAN_SLEEP is the stack's safe idle boundary. Between offline scans,
       explicitly release RX/HFCLK as well as sleeping the ZBOSS thread.
       Keep the thread/timers alive so the controller clock and retries run.
       Never interrupt an active commissioning window or a joined parent. */
    if (sig == ZB_COMMON_SIGNAL_CAN_SLEEP && !atomic_get(&link_ready) && !local_pair_pending &&
        !zigbee_network_join_commissioning_active())
        zb_trans_enter_sleep();
    /* A completed failed reboot attempt is no longer commissioning. The SDK
       starts/tracks any subsequent steering separately. */
    if (sig == ZB_BDB_SIGNAL_DEVICE_REBOOT && status != RET_OK)
        zigbee_network_join_commissioning_set_active(false);
    if (sig == ZB_ZDO_SIGNAL_SKIP_STARTUP ||
        (status == RET_OK && (sig == ZB_BDB_SIGNAL_DEVICE_FIRST_START ||
                              sig == ZB_BDB_SIGNAL_DEVICE_REBOOT)))
        apply_receiver_policy();
    atomic_set(&handler_stage, 2);
    zb_ret_t rc = zigbee_default_signal_handler(buf);
    atomic_set(&handler_stage, 3);
    if (rc != RET_OK)
        LOG_WRN("Signal handler: %d", rc);
    if (sig == ZB_BDB_SIGNAL_STEERING_CANCELLED) {
        join_cancel_pending = false;
        if (status == RET_OK) {
            /* SDK cancellation handling finishes the attempt, but omits this
               tracking flag. Clear only after successful cancellation. */
            zigbee_network_join_commissioning_set_active(false);
            LOG_INF("Offline scan cancelled; radio can idle between retries");
        } else {
            LOG_WRN("Scan cancellation status %d; waiting for completion", status);
        }
    }
    if (sig == ZB_BDB_SIGNAL_STEERING || sig == ZB_BDB_SIGNAL_DEVICE_REBOOT ||
        sig == ZB_BDB_SIGNAL_TC_REJOIN_DONE)
        join_cancel_pending = false;
    if (sig == ZB_ZDO_SIGNAL_LEAVE && local_pair_pending) {
        local_pair_pending = false;
        if (status == RET_OK)
            user_input_indicate(); /* Also resume when old offline retries had stopped. */
        else {
            pair_interrupted_expected = false;
            LOG_WRN("Local pairing reset failed: %d; repeat long hold", status);
        }
    }
    if (status == RET_OK && (sig == ZB_BDB_SIGNAL_STEERING || sig == ZB_BDB_SIGNAL_DEVICE_REBOOT ||
                             sig == ZB_BDB_SIGNAL_TC_REJOIN_DONE)) {
        atomic_set(&link_ready, 1);
        resume_reporting();
        gl_rejoin_reset(&rejoin_policy);
        pair_interrupted_expected = false;
        /* Joining resets PIM interval; set it after each successful join/rejoin. */
        configure_parent_polling();
        zb_int8_t tx_power;
        zb_trans_get_tx_power(&tx_power);
        LOG_INF("TX power after join: override=%u requested=%d dBm driver=%d dBm",
                (unsigned)IS_ENABLED(CONFIG_GLADE_CONFIGURE_TX_POWER),
                CONFIG_GLADE_TX_POWER_DBM, tx_power);
        if (!metadata_busy)
            metadata_next(0);
        LOG_INF("Polling: idle=%u ms, active ceiling=%u ms, interaction=%u ms",
                CONFIG_GLADE_LONG_POLL_MS, CONFIG_GLADE_ACTIVE_POLL_MS,
                CONFIG_GLADE_INTERACTIVE_POLL_MS);
        log_network_status();
    }
    watch_join_window();
    atomic_set(&handler_stage, 4);
    if (buf)
        zb_buf_free(buf);
    atomic_set(&handler_stage, 0);
}

/* Serialize channel-table updates: one stack-owned buffer until completion. */
static void tx_power_set(zb_bufid_t buf, zb_uint16_t channel);
static void tx_power_done(zb_bufid_t buf) {
    zb_tx_power_params_t *p = zb_buf_begin(buf);
    unsigned channel = p->channel;
    if (p->status != RET_OK)
        LOG_ERR("TX power: channel=%u requested=%d status=%d", channel,
                CONFIG_GLADE_TX_POWER_DBM, (int)p->status);
    if (channel < 26)
        tx_power_set(buf, channel + 1);
    else {
        zb_int8_t actual;
        zb_trans_get_tx_power(&actual);
        LOG_INF("TX power: requested=%d dBm driver=%d dBm", CONFIG_GLADE_TX_POWER_DBM, actual);
        zb_buf_free(buf);
    }
}
static void tx_power_set(zb_bufid_t buf, zb_uint16_t channel) {
    zb_tx_power_params_t *p = zb_buf_initial_alloc(buf, sizeof(*p));
    p->page = ZB_CHANNEL_PAGE0_2_4_GHZ;
    p->channel = channel;
    p->tx_power = CONFIG_GLADE_TX_POWER_DBM;
    p->cb = tx_power_done;
    zb_set_tx_power_async(buf);
}
static void analog_init(struct analog *a, const char *name, float min, float max, float resolution,
                        unsigned units) {
    a->min = min;
    a->max = max;
    a->resolution = resolution;
    a->units = units;
    ZB_ZCL_SET_STRING_VAL(a->description, name, strlen(name));
}
static void binary_init(struct binary *b, const char *name) {
    ZB_ZCL_SET_STRING_VAL(b->description, name, strlen(name));
}
static void configure_network_storage(void) {
    /* Only a genuinely missing application record marks a fresh namespace.
     * Normal updates retain pairing; an unreadable record must not erase it. */
    bool fresh = gl_settings_is_fresh();
    zigbee_erase_persistent_storage(fresh ? ZB_TRUE : ZB_FALSE);
    if (fresh)
        LOG_INF("Fresh Glade install: clearing old Zigbee credentials; application defaults active");
}
void gl_zigbee_init(void) {
    basic.zcl_version = ZB_ZCL_VERSION;
    basic.app_version = GL_FIRMWARE_APP_REVISION;
    basic.stack_version = 10;
    basic.hw_version = 1;
    basic.power_source = ZB_ZCL_BASIC_POWER_SOURCE_BATTERY;
    ZB_ZCL_SET_STRING_VAL(basic.mf_name, "GladeDIY", 8);
    ZB_ZCL_SET_STRING_VAL(basic.model_id, "GL-NRF52840-INT", 15);
    _Static_assert(sizeof(GL_FIRMWARE_BUILD_ID) <= sizeof(basic.sw_ver),
                   "Firmware build ID exceeds Zigbee Basic string storage");
    ZB_ZCL_SET_STRING_VAL(basic.date_code, GL_FIRMWARE_RELEASE_DATE, 8);
    ZB_ZCL_SET_STRING_VAL(basic.sw_ver, GL_FIRMWARE_BUILD_ID, sizeof(GL_FIRMWARE_BUILD_ID) - 1);
    analog_init(&ao[0], "Spray interval", 1, 1440, 1, 72);
    analog_init(&ao[1], "Sprays per can", 1, 100000, 1, 95);
    /* Standard Analog Output application types: time and count. Only AO
       exposes these; AI application types can override engineering units. */
    ao[0].application_type = 14UL << 16;
    ao[1].application_type = 12UL << 16;
    const char *names[] = {"Estimated lifetime sprays", "Sprays used (est.)", "Sprays remaining (est.)",
                           "Can remaining (est.)", "MCU supply voltage", "Time since estimated spray"};
    for (unsigned i = 0; i < 6; i++)
        analog_init(&ai[i], names[i], 0, i == 3 ? 100 : 4294967295.0f, i == 4 ? 0.01f : 1,
                    i == 3 ? 98 : (i == 4 ? 5 : (i == 5 ? 72 : 95)));
    binary_init(&bi[0], "Can registered");
    binary_init(&bi[1], "Can low");
    binary_init(&bi[2], "Storage fault");
    binary_init(&bo[2], "Automatic spraying");
    binary_init(&bo[0], "Manual spray");
    binary_init(&bo[1], "New can installed");
    configure_network_storage();
    zb_set_ed_timeout(ED_AGING_TIMEOUT_64MIN);
    zb_set_keepalive_timeout(ZB_MILLISECONDS_TO_BEACON_INTERVAL(CONFIG_GLADE_LONG_POLL_MS));
    zigbee_configure_sleepy_behavior(!IS_ENABLED(CONFIG_GLADE_AWAKE_DIAGNOSTIC));
    atomic_set(&actual_rx_idle, zb_get_rx_on_when_idle());
    if (IS_ENABLED(CONFIG_GLADE_AWAKE_DIAGNOSTIC))
        LOG_WRN("AWAKE USB DIAGNOSTIC: receiver stays on; use USB power");
    ZB_AF_REGISTER_DEVICE_CTX(&device_ctx);
    for (unsigned i = 1; i <= 6; i++)
        ZB_AF_SET_ENDPOINT_HANDLER(i, endpoint_handler);
    started = true;
    atomic_set(&last_heartbeat, (atomic_val_t)k_uptime_get_32());
    refresh(0);
    if (IS_ENABLED(CONFIG_GLADE_CONFIGURE_TX_POWER)) {
        zb_ret_t power_rc = zb_buf_get_out_delayed_ext(tx_power_set, 11, 0);
        if (power_rc != RET_OK)
            LOG_ERR("Cannot schedule TX power setup: %d", (int)power_rc);
    }
    zigbee_enable();
    ZB_SCHEDULE_APP_CALLBACK(heartbeat, 0);
}
void gl_zigbee_publish(void) {
    /* Coalesce multiple controller changes into one stack-owned refresh.
     * Never take a ZBOSS lock while the controller might hold its state mutex. */
    if (started && atomic_get(&link_ready) && atomic_cas(&publish_pending, 0, 1)) {
        if (ZB_SCHEDULE_APP_CALLBACK(refresh, 0) != RET_OK)
            atomic_clear(&publish_pending);
    }
}
static void interaction(zb_uint8_t unused) {
    ARG_UNUSED(unused);
    gl_rejoin_reset(&rejoin_policy);
    request_reconnect();
    if (atomic_get(&link_ready))
        extend_fast_poll(CONFIG_GLADE_INTERACTIVE_POLL_MS);
}
void gl_zigbee_interaction(void) {
    if (started)
        (void)ZB_SCHEDULE_APP_CALLBACK(interaction, 0);
}
static void pair(zb_uint8_t unused) {
    /* Physical long hold clears network context only. Cancel outstanding work
     * first so an old join/report completion cannot revive the previous link. */
    ARG_UNUSED(unused);
    if (local_pair_pending)
        return;
    pair_interrupted_expected = zigbee_network_join_commissioning_active();
    zigbee_network_rejoin_abort(); /* Stop old helper retries before resetting BDB. */
    (void)ZB_SCHEDULE_APP_ALARM_CANCEL(join_window_expired, 0);
    join_guard_armed = join_cancel_pending = false;
    (void)ZB_SCHEDULE_APP_ALARM_CANCEL(fast_poll_expired, 0);
    fast_poll_until_ms = 0;
    atomic_clear(&fast_poll_remaining_ms);
    zb_zdo_pim_turbo_poll_continuous_leave(0);
    atomic_clear(&link_ready);
    atomic_clear(&publish_pending);
    metadata_reset();
    pause_reporting();
    memset(paused_reports, 0, sizeof(paused_reports));
    memset(action_history, 0, sizeof(action_history));
    gl_rejoin_reset(&rejoin_policy);
    LOG_INF("Local pairing reset: retaining interval and spray counters");
    /* SDK local BDB reset clears Zigbee datasets, preserving application NVS.
       Its LEAVE signal starts the SDK's tracked factory-new steering process. */
    apply_receiver_policy();
    local_pair_pending = true;
    zb_bdb_reset_via_local_action(0);
}
void gl_zigbee_pair(void) {
    if (started && ZB_SCHEDULE_APP_CALLBACK(pair, 0) != RET_OK)
        LOG_WRN("Unable to schedule local pairing reset; repeat long hold");
}
bool gl_zigbee_healthy(void) {
    /* Parent loss is not a watchdog fault. Only an absent stack heartbeat is;
     * the unsigned delta also handles the 32-bit millisecond clock wrapping. */
    return !started ||
           (uint32_t)(k_uptime_get_32() - (uint32_t)atomic_get(&last_heartbeat)) < 90000;
}

void gl_zigbee_diagnostics(void) {
    if (IS_ENABLED(CONFIG_LOG)) {
        uint32_t age = k_uptime_get_32() - (uint32_t)atomic_get(&last_heartbeat);
        /* Read atomics and hardware only: never acquire a ZBOSS lock from main. */
        LOG_INF("Health: hb_age=%u ms signal=%u stage=%u link=%u commissioning=%u RADIO=%u HFCLK=0x%x unavailable=%u rx_idle=%u fast_poll_ms=%u",
                age, (unsigned)atomic_get(&latest_signal), (unsigned)atomic_get(&handler_stage),
                (unsigned)atomic_get(&link_ready),
                (unsigned)zigbee_network_join_commissioning_active(),
                (unsigned)NRF_RADIO->STATE, (unsigned)NRF_CLOCK->HFCLKSTAT,
                (unsigned)atomic_get(&unavailable_count), (unsigned)atomic_get(&actual_rx_idle),
                (unsigned)atomic_get(&fast_poll_remaining_ms));
        uint32_t last_rx = (uint32_t)atomic_get(&last_incoming_ms);
        LOG_INF("ZCL traffic: reads=%u reporting_config=%u writes=%u last_rx_age_ms=%u",
                (unsigned)atomic_get(&incoming_reads),
                (unsigned)atomic_get(&incoming_reports_config),
                (unsigned)atomic_get(&incoming_writes),
                (unsigned)(last_rx ? k_uptime_get_32() - last_rx : UINT32_MAX));
        LOG_INF("Write responses: delivered=%u failed=%u",
                (unsigned)atomic_get(&write_response_ok),
                (unsigned)atomic_get(&write_response_failed));
#if defined(CONFIG_GLADE_MAC_DIAGNOSTICS)
        struct gl_mac_stats mac;
        gl_mac_stats_snapshot(&mac);
        LOG_INF("MAC: tx=%u polls=%u rejected=%u done=%u ack=%u pending=%u failed=%u last_error=%u",
                (unsigned)mac.tx, (unsigned)mac.polls, (unsigned)mac.rejected,
                (unsigned)mac.done, (unsigned)mac.ack, (unsigned)mac.pending,
                (unsigned)mac.failed, (unsigned)mac.last_error);
        LOG_INF("Polls: completed=%u failed=%u max_attempt_gap_ms=%u ack_seen=%u ack_age_ms=%u failure_streak=%u max_streak=%u",
                (unsigned)mac.poll_done, (unsigned)mac.poll_failed,
                (unsigned)mac.poll_gap_max_ms, (unsigned)mac.poll_ack_seen,
                (unsigned)(mac.poll_ack_seen ? mac.poll_ack_age_ms : UINT32_MAX),
                (unsigned)mac.poll_failure_streak, (unsigned)mac.poll_failure_max);
#endif
    }
}
