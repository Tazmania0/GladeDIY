"""Exercise actual firmware scan-guard functions against asynchronous SDK stubs."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).parents[1]

def test_join_guard_handles_online_completion_and_buffer_pressure(tmp_path):
    source = (ROOT / "src/zigbee/zigbee_device.c").read_text()
    start = source.index("static void join_window_expired(")
    end = source.index("/* A BDB failure", start)
    harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t zb_uint8_t;
#define ARG_UNUSED(x) ((void)(x))
#define RET_OK 0
#define CONFIG_ZIGBEE_DEV_REJOIN_TIMEOUT_MS 120000
#define ZB_MILLISECONDS_TO_BEACON_INTERVAL(x) (x)
#define LOG_INF(...) ((void)0)
#define LOG_WRN(...) ((void)0)
static bool join_guard_armed, join_cancel_pending, commissioning;
static int link_ready, alarm_delay, alarm_calls, cancel_calls, cancelled_buffer;
static int buffer_available = 33, alarm_result;
static int atomic_get(int *p) { return *p; }
static bool zigbee_network_join_commissioning_active(void) { return commissioning; }
static zb_uint8_t zb_buf_get_out(void) { return buffer_available; }
static void bdb_cancel_joining(zb_uint8_t buf) { cancel_calls++; cancelled_buffer = buf; }
static int schedule(int delay) { alarm_calls++; alarm_delay = delay; return alarm_result; }
static int cancel_alarm(void) { alarm_delay = 0; return 0; }
#define ZB_SCHEDULE_APP_ALARM(fn,param,delay) schedule(delay)
#define ZB_SCHEDULE_APP_ALARM_CANCEL(fn,param) cancel_alarm()
""" + source[start:end] + r"""
int main(void) {
    watch_join_window();
    assert(!join_guard_armed && alarm_calls == 0);
    commissioning = true;
    watch_join_window();
    assert(join_guard_armed && alarm_delay == 120000);
    watch_join_window();
    assert(alarm_calls == 1); /* Signals must not keep extending the deadline. */
    link_ready = 1;
    join_window_expired(0);
    assert(cancel_calls == 0 && !join_guard_armed); /* Join wins the deadline race. */
    link_ready = 0;
    watch_join_window();
    buffer_available = 0;
    join_window_expired(0);
    assert(join_guard_armed && alarm_delay == 100 && !join_cancel_pending);
    buffer_available = 33;
    join_window_expired(0);
    assert(cancel_calls == 1 && cancelled_buffer == 33 && join_cancel_pending);
    watch_join_window();
    join_window_expired(0);
    assert(cancel_calls == 1); /* Await SDK completion; no duplicate buffer ownership. */
    commissioning = false;
    join_cancel_pending = false; /* SDK cancellation/completion notification. */
    watch_join_window();
    assert(!join_guard_armed);
    commissioning = true;
    watch_join_window();
    commissioning = false; /* Attempt finishes before the guard alarm fires. */
    join_window_expired(0);
    assert(cancel_calls == 1);
    commissioning = true;
    alarm_result = -1;
    watch_join_window();
    assert(!join_guard_armed);
    alarm_result = 0;
    watch_join_window();
    assert(join_guard_armed);
    commissioning = false;
    watch_join_window();
    assert(!join_guard_armed && alarm_delay == 0);
    return 0;
}
"""
    cfile = tmp_path / "guard.c"
    exe = tmp_path / "guard.exe"
    cfile.write_text(harness)
    subprocess.run([str(ROOT / ".test-tools/ziglang/zig.exe"), "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(cfile), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def test_offline_reporting_pause_preserves_gateway_configuration(tmp_path):
    source = (ROOT / "src/zigbee/zigbee_device.c").read_text()
    start = source.index("static void pause_reporting(")
    end = source.index("static void set_value(", start)
    harness = r"""
#include <assert.h>
#include <stdint.h>
typedef uint8_t zb_uint8_t;
#define BIT(i) (1u << (i))
#define RET_OK 0
#define ZB_ZCL_CONFIGURE_REPORTING_SEND_REPORT 0
#define ZB_ZCL_REPORTING_SLOT_BUSY 1
#define ZB_ZCL_REPORTING_STOP 8
#define ZB_ZCL_GET_REPORTING_FLAG(r,f) ((r)->flags & (f))
#define ZB_ZCL_CLR_ALL_REPORTING_FLAGS(r) ((r)->flags = 0)
typedef struct {
 uint8_t direction, ep, cluster_role, flags;
 uint16_t cluster_id, attr_id, manuf_code, min_interval, max_interval;
} zb_zcl_reporting_info_t;
typedef struct { uint8_t rep_info_count; zb_zcl_reporting_info_t *reporting_info; } zb_af_endpoint_desc_t;
static zb_zcl_reporting_info_t entries[4];
static zb_af_endpoint_desc_t contexts[6];
static zb_af_endpoint_desc_t *endpoints[6];
static zb_uint8_t paused_reports[6];
static unsigned stops, starts, fail_attr, timers, adjustments, invalid_attr;
typedef struct { int unused; } zb_zcl_attr_t;
static zb_zcl_attr_t attribute;
static zb_zcl_attr_t *zb_zcl_get_attr_desc_manuf_a(unsigned ep,unsigned cl,unsigned role,unsigned attr,unsigned mf) {
 (void)ep;(void)cl;(void)role;(void)mf; return attr==invalid_attr ? 0 : &attribute;
}
static zb_zcl_reporting_info_t *find(unsigned ep,unsigned cl,unsigned role,unsigned attr,unsigned mf) {
 for(unsigned i=0;i<4;i++) {
  zb_zcl_reporting_info_t *r=&entries[i];
  if(r->ep==ep && r->cluster_id==cl && r->cluster_role==role && r->attr_id==attr && r->manuf_code==mf) return r;
 }
 assert(0); return 0;
}
static int zb_zcl_stop_attr_reporting_manuf(unsigned ep,unsigned cl,unsigned role,unsigned attr,unsigned mf) {
 stops++; if(attr==fail_attr) return 1;
 find(ep,cl,role,attr,mf)->flags |= ZB_ZCL_REPORTING_STOP; return 0;
}
static int zb_zcl_start_attr_reporting_manuf(unsigned ep,unsigned cl,unsigned role,unsigned attr,unsigned mf) {
 starts++; find(ep,cl,role,attr,mf)->flags &= ~ZB_ZCL_REPORTING_STOP; return 0;
}
static void zb_zcl_update_reporting_info(zb_zcl_reporting_info_t *r) { assert(r->min_interval==30 && r->max_interval==900); timers++; }
static void zb_zcl_adjust_reporting_timer(unsigned unused) { (void)unused; adjustments++; }

""" + source[start:end] + r"""
int main(void) {
 for(unsigned i=0;i<6;i++) endpoints[i]=&contexts[i];
 contexts[0].rep_info_count=3;contexts[0].reporting_info=&entries[0];
 contexts[1].rep_info_count=1;contexts[1].reporting_info=&entries[3];
 for(unsigned i=0;i<4;i++) {
  entries[i]=(zb_zcl_reporting_info_t){.ep=i==3?2:1,.cluster_id=12,.cluster_role=1,.attr_id=i+1,
   .manuf_code=0xffff,.flags=1,.min_interval=30,.max_interval=900};
 }
 entries[1].flags |= 8; /* Deliberately disabled by gateway. */
 entries[2].direction=1; /* Receive timeout, not outgoing telemetry. */
 pause_reporting();
 assert(stops==2 && entries[0].flags==9 && entries[3].flags==9);
 assert(paused_reports[0]==1 && paused_reports[1]==1);
 assert(entries[1].flags==9 && entries[2].flags==1);
 for(unsigned i=0;i<4;i++) assert(entries[i].min_interval==30 && entries[i].max_interval==900);
 pause_reporting();assert(stops==2); /* Duplicate unavailable signals do not reconfigure. */
 resume_reporting();
 assert(starts==2 && timers==2 && adjustments==1 && entries[0].flags==1 && entries[3].flags==1);
 assert(entries[1].flags==9 && entries[2].flags==1);
 assert(paused_reports[0]==0 && paused_reports[1]==0);
 fail_attr=4;
 pause_reporting();assert(stops==4 && paused_reports[1]==0);
 resume_reporting();assert(starts==3); /* A failed pause is never spuriously resumed. */
 fail_attr=0;pause_reporting();
 entries[3].flags=0; /* Gateway/stack dropped this slot before rejoining. */
 resume_reporting();assert(starts==4 && entries[3].flags==0);
 entries[3].flags=1;invalid_attr=4;
 pause_reporting();assert(entries[3].flags==0 && paused_reports[1]==0);
 resume_reporting();assert(entries[3].flags==0); /* Invalid restored record must never resume. */
 return 0;
}
"""
    cfile = tmp_path / "reporting.c"
    exe = tmp_path / "reporting.exe"
    cfile.write_text(harness)
    subprocess.run([str(ROOT / ".test-tools/ziglang/zig.exe"), "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(cfile), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
