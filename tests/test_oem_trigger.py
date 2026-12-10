"""Exercise actual GPIO transition/counting and finite fast-poll functions."""
from pathlib import Path
import subprocess
ROOT=Path(__file__).parents[1]
def run_c(tmp_path,name,code):
    src=tmp_path/(name+'.c');exe=tmp_path/(name+'.exe');src.write_text(code)
    subprocess.run([str(ROOT/'.test-tools/ziglang/zig.exe'),'cc','-std=c11','-Wall','-Wextra','-Werror',str(src),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
def test_common_actuator_completion_and_failed_start(tmp_path):
    source=(ROOT/'src/app/controller.c').read_text()
    a=source.index('static int drive_trigger(');b=source.index('static void shorten(',a)
    code=r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
struct gl_actuator_result {int status;bool positioning;int64_t finished_ms;};
static int start_result,starts,counts;
static int64_t counted_at,flash_after_ms;
static bool trigger_released,manual_active,reset_skip_trigger,ready,led,spray_pending;
static struct {bool trigger_active;int config;} state;
static struct {int64_t until_ms,next_ms;} timer;
static struct gl_actuator_result result;
static int gl_actuator_start(bool positioning) {(void)positioning;starts++;return start_result;}
static bool gl_actuator_collect(struct gl_actuator_result *r) {if(!ready)return false;ready=false;*r=result;return true;}
static void gl_timer_activity(void *t,void *c,int64_t now) {(void)t;(void)c;timer.next_ms=now+60000;}
static void gl_board_status(bool v) {led=v;}
static void complete_spray(int64_t t) {counts++;counted_at=t;}
#define CONFIG_GLADE_MOTOR_QUIET_MS 20000
#define LOG_INF(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define LOG_ERR(...) ((void)0)
"""+source[a:b]+r"""
int main(void) {
 assert(!drive_trigger(false,0) && !starts && !counts);
 assert(!drive_trigger(true,10) && starts==1 && trigger_released && led);
 assert(!drive_trigger(true,20) && starts==1 && !counts);
 /* Controller wakeups do not end the physical cycle. */
 assert(!drive_trigger(false,210) && trigger_released && !counts);
 ready=true;result=(struct gl_actuator_result){0,false,211};
 assert(!drive_trigger(false,212) && counts==1 && counted_at==211 && !trigger_released && !led);
 assert(flash_after_ms==20211);
 assert(!drive_trigger(false,213) && counts==1);
 start_result=-5;
 assert(drive_trigger(true,300)==-5 && !trigger_released && !timer.until_ms);
 assert(counts==1 && timer.next_ms==60300);
 start_result=0;assert(!drive_trigger(true,400));
 ready=true;result=(struct gl_actuator_result){-5,false,500};reset_skip_trigger=true;
 assert(!drive_trigger(false,500) && counts==1 && !reset_skip_trigger);
 ready=true;result=(struct gl_actuator_result){0,true,600};
 assert(!drive_trigger(false,600) && counts==1 && flash_after_ms==20600);
 return 0;
}
"""
    run_c(tmp_path,'trigger',code)

def test_initial_window_survives_reads_then_expires(tmp_path):
    source=(ROOT/'src/zigbee/zigbee_device.c').read_text()
    a=source.index('static void fast_poll_expired(');b=source.index('/* Network restoration',a)
    code=r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t zb_uint8_t;
typedef uint32_t zb_uint32_t;
static int64_t now,fast_poll_until_ms;
static int link_ready=1,fast_poll_remaining_ms;
static unsigned window,scheduled,stops,long_poll,keepalive;
static int schedule_result,last_heartbeat,actual_rx_idle;
typedef int atomic_val_t;
#define ARG_UNUSED(x) ((void)(x))
#define CONFIG_GLADE_LONG_POLL_MS 5000
#define CONFIG_GLADE_ACTIVE_POLL_MS 1000
#define CONFIG_ZIGBEE_DEV_REJOIN_TIMEOUT_MS 120000
#define CONFIG_LOG 0
#define IS_ENABLED(x) (x)
#define MAX(a,b) ((a)>(b)?(a):(b))
#define gl_rejoin_due(...) false
#define user_input_indicate() ((void)0)
#define request_reconnect() ((void)0)
#define watch_join_window() ((void)0)
#define log_network_status() ((void)0)
#define refresh(x) ((void)(x))
static unsigned k_uptime_get_32(void) {return (unsigned)now;}
static int zb_get_rx_on_when_idle(void) {return 0;}
static void poll_readback_request(uint8_t buf) {(void)buf;}
static int zb_buf_get_out_delayed(void (*cb)(uint8_t)) {(void)cb;return 0;}
#define RET_OK 0
#define LOG_INF(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define ZB_MILLISECONDS_TO_BEACON_INTERVAL(x) (x)
static int atomic_get(int *v) {return *v;}
static void atomic_set(int *v,int n) {*v=n;}
static void atomic_clear(int *v) {*v=0;}
static int64_t k_uptime_get(void) {return now;}
static void zb_zdo_pim_set_long_poll_interval(unsigned n) {long_poll=n;}
static void zb_set_keepalive_timeout(unsigned n) {keepalive=n;}
static void zb_zdo_pim_start_turbo_poll_continuous(unsigned n) {window=n;}
static void zb_zdo_pim_turbo_poll_continuous_leave(unsigned n) {(void)n;stops++;}
static int schedule(void (*cb)(uint8_t),int param,int delay) {(void)cb;(void)param;scheduled=delay;return schedule_result;}
static int cancel(void (*cb)(uint8_t),int param) {(void)cb;(void)param;return 0;}
#define ZB_SCHEDULE_APP_ALARM schedule
#define ZB_SCHEDULE_APP_ALARM_CANCEL cancel
"""+source[a:b]+source[source.index('static void heartbeat('):source.index('static bool consume_pair_interruption(')]+r"""
int main(void) {
 extend_fast_poll(300000);assert(window==300000 && scheduled==300000);
 assert(long_poll==1000 && keepalive==1000);
 now=30000;extend_fast_poll(60000);assert(window==270000 && fast_poll_until_ms==300000);
 now=280000;extend_fast_poll(60000);assert(window==60000 && fast_poll_until_ms==340000);
 now=300000;fast_poll_expired(0);assert(!stops && scheduled==40000);
 now=340000;fast_poll_expired(0);assert(stops==1 && !fast_poll_remaining_ms && !fast_poll_until_ms);
 assert(long_poll==5000 && keepalive==5000);
 now=400000;extend_fast_poll(60000);assert(long_poll==1000 && keepalive==1000);
 now=460000;fast_poll_expired(0);assert(long_poll==5000 && keepalive==5000);
 link_ready=0;extend_fast_poll(60000);assert(!fast_poll_until_ms);
 /* Alarm allocation failure must not leave the faster ceiling indefinitely. */
 link_ready=1;schedule_result=-1;now=500000;extend_fast_poll(60000);
 assert(long_poll==1000);now=561000;heartbeat(0);
 assert(long_poll==5000 && keepalive==5000 && !fast_poll_until_ms);
 return 0;
}
"""
    run_c(tmp_path,'fastpoll',code)

def test_button_edges_coalesce_before_controller_queue(tmp_path):
    source=(ROOT/'src/board/board.c').read_text()
    a=source.index('static void button_debounced(');b=source.index('int gl_board_init(',a)
    code=r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
struct k_work {int reserved;};
struct k_work_delayable {struct k_work work;};
struct device {int reserved;};
struct gpio_callback {int reserved;};
static int button,level,events;
static int64_t now,due,last_event;
static bool reported;
static int gpio_pin_get_dt(int *pin) {(void)pin;return level;}
static int64_t k_uptime_get(void) {return now;}
static void capture(bool v,int64_t t) {events++;reported=v;last_event=t;}
static void (*handler)(bool,int64_t)=capture;
#define ARG_UNUSED(x) ((void)(x))
#define K_MSEC(x) (x)
#define K_WORK_DELAYABLE_DEFINE(name,cb) static struct k_work_delayable name
static int k_work_reschedule(struct k_work_delayable *w,int delay) {(void)w;due=now+delay;return 0;}
"""+source[a:b]+r"""
int main(void) {
 for(now=0;now<100;now++) {level=now%2;input_irq(0,0,8);}
 assert(events==0 && due==119);
 now=119;level=1;button_debounced(&button_work.work);
 assert(events==1 && reported && last_event==119);
 now=300;level=0;input_irq(0,0,8);assert(due==320 && events==1);
 now=320;button_debounced(&button_work.work);assert(events==2 && !reported);
 level=-1;button_debounced(&button_work.work);assert(events==2);
 return 0;
}
"""
    run_c(tmp_path,'debounce',code)
