"""Exercise actual join-time parent polling configuration against SDK stubs."""
from pathlib import Path
import subprocess
ROOT=Path(__file__).parents[1]
def test_parent_polling_and_readback(tmp_path):
    source=(ROOT / 'src/zigbee/zigbee_device.c').read_text()
    start=source.index('static void poll_readback(')
    end=source.index('static void log_network_status(',start)
    code=r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t zb_uint8_t;
typedef bool zb_bool_t;
typedef struct {unsigned interval;} zb_zdo_pim_get_long_poll_interval_resp_t;
static zb_zdo_pim_get_long_poll_interval_resp_t response;
static unsigned keepalive,long_poll,window,readbacks,freed;
static int link_ready=1,actual_rx_idle;
static bool rx=true;
static unsigned receiver_updates;
static bool permit,retry,logging=true,awake;
#define CONFIG_GLADE_LONG_POLL_MS 5000
#define CONFIG_GLADE_INTERACTIVE_POLL_MS 60000
#define CONFIG_GLADE_JOIN_POLL_MS 300000
#define CONFIG_LOG logging
#define CONFIG_GLADE_AWAKE_DIAGNOSTIC awake
#define IS_ENABLED(x) (x)
#define ZB_TRUE true
#define ZB_FALSE false
#define RET_OK 0
#define LOG_INF(...) log_stub(__VA_ARGS__)
static void log_stub(const char *fmt,...) {(void)fmt;}
static unsigned zb_nwk_get_parent(void) {return 0;}
#define LOG_WRN(...) ((void)0)
#define ZB_MILLISECONDS_TO_BEACON_INTERVAL(x) ((x)/16)
#define ZB_BUF_GET_PARAM(buf,type) ((void)(buf),(type*)&response)
static int atomic_get(int *p) {return *p;}
static void atomic_set(int *p,int v) {*p=v;}
static bool zb_get_rx_on_when_idle(void) {return rx;}
static void zb_set_rx_on_when_idle(bool v) {rx=v;receiver_updates++;}
static void zb_buf_free(uint8_t b) {(void)b;freed++;}
static void zb_set_keepalive_timeout(unsigned v) {keepalive=v;}
static void zb_zdo_pim_set_long_poll_interval(unsigned v) {long_poll=v;}
static void zb_zdo_pim_permit_turbo_poll(bool v) {permit=v;}
static void zb_zdo_pim_toggle_turbo_poll_retry_feature(bool v) {retry=v;}
static void extend_fast_poll(unsigned v) {window=v;}
static int zb_buf_get_out_delayed(void (*cb)(uint8_t)) {cb(33);return 0;}
static void zb_zdo_pim_get_long_poll_interval_req(uint8_t b,void (*cb)(uint8_t)) {
 readbacks++;response.interval=long_poll;cb(b);
}
"""+source[start:source.index("/* Explicitly finite fast-poll hold",start)]+source[source.index("static void apply_receiver_policy(",start):end]+r"""
int main(void) {
 configure_parent_polling();
 assert(!rx && !actual_rx_idle && receiver_updates==1);
 assert(keepalive==5000/16 && long_poll==5000 && window==300000 && permit && retry);
 assert(readbacks==1 && freed==1);
 /* Joining/restoration may reset defaults: configure again every time. */
 long_poll=60000;retry=false;rx=true;configure_parent_polling();
 assert(!rx && !actual_rx_idle && receiver_updates==2);
 assert(long_poll==5000 && retry && readbacks==2 && freed==2);
 logging=false;configure_parent_polling();assert(readbacks==2);
 awake=true;apply_receiver_policy();assert(rx && actual_rx_idle);
 awake=false;apply_receiver_policy();assert(!rx && !actual_rx_idle);
 logging=true;link_ready=0;poll_readback_request(33);
 assert(readbacks==2 && freed==3);
 return 0;
}
"""
    cfile=tmp_path/'polling.c';exe=tmp_path/'polling.exe';cfile.write_text(code)
    subprocess.run([str(ROOT/'.test-tools/ziglang/zig.exe'),'cc','-std=c11','-Wall','-Wextra','-Werror',str(cfile),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
