"""Exercise controller APIs, deferred persistence, and native-write interleavings."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).parents[1]


def test_controller_motor_holdoff_and_atomic_native_settings(tmp_path):
    # Compile actual controller API bodies with deterministic queue/time/storage
    # substitutes. This checks interleavings without copying the business logic.
    source = (ROOT / 'src/app/controller.c').read_text()
    init = source[source.index('int gl_controller_init('):source.index('void gl_controller_snapshot(')]
    api = source[source.index('void gl_controller_snapshot('):source.index('static void count_spray(')]
    counting = source[source.index('static void count_spray('):source.index('static void shorten(')]
    zigbee = (ROOT / 'src/zigbee/zigbee_device.c').read_text()
    execute = zigbee[zigbee.index('static uint8_t execute('):zigbee.index('/* Replay metadata')]
    code = r'''
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <string.h>
#include "app/controller.h"
#include "app/actuator.h"
#include "zigbee/native_protocol.h"
static struct gl_snapshot state;
static struct gl_timer timer;
static struct gl_button button;
static bool storage_loaded,button_level,manual_active,boot_spray_counted,storage_dirty;
static int64_t save_retry,flash_after_ms,now;
static uint32_t pending_can_token;
static bool reset_skip_trigger,trigger_released,spray_pending;
static int wdt_channel,wdt,state_lock,lock_depth,wakes;
static bool boot_account=true,fail_save,present,interleave_off;
static int fail_load,save_calls,edges,save_delay,gpio_result;
static bool gl_settings_is_fresh(void) {return !present && !fail_load;}
static uint8_t record[GL_RECORD_BYTES];
#define CONFIG_GLADE_MX1508 0
#define CONFIG_GLADE_INITIAL_REVERSE_MS 30
#define CONFIG_GLADE_OEM_BOOT_SPRAY boot_account
#define CONFIG_GLADE_TRIGGER_PULSE_MS 200
#define CONFIG_GLADE_MOTOR_QUIET_MS 20000
#define IS_ENABLED(x) (x)
#define LOG_INF(...) ((void)0)
#define LOG_ERR(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define K_FOREVER 0
#define WDT_FLAG_RESET_SOC 1
#define WDT_OPT_PAUSE_HALTED_BY_DBG 2
struct wdt_timeout_cfg {struct {int min,max;} window;int flags;};
static void k_mutex_lock(int *m,int timeout) {(void)m;(void)timeout;assert(!lock_depth);lock_depth=1;}
static void k_mutex_unlock(int *m) {
 (void)m;assert(lock_depth==1);lock_depth=0;
 if(interleave_off){interleave_off=false;assert(!gl_controller_set_enabled(false));}
}
static void wake(void) {wakes++;}
static int64_t k_uptime_get(void) {return now;}
static void input(bool level,int64_t ms) {(void)level;(void)ms;}
static int gl_board_init(void (*cb)(bool,int64_t)) {(void)cb;return 0;}
static int gl_board_button(void) {return 0;}
static int device_is_ready(int d) {(void)d;return 1;}
static int wdt_install_timeout(int d,struct wdt_timeout_cfg *c) {(void)d;(void)c;return 0;}
static int wdt_setup(int d,int flags) {(void)d;(void)flags;return 0;}
static bool motor_busy;
static int64_t motor_end;
int gl_actuator_init(void (*cb)(void)) {(void)cb;motor_busy=false;return 0;}
bool gl_actuator_busy(void) {return motor_busy;}
int gl_actuator_start(bool positioning) {
 assert(!positioning);
 if(gpio_result)return gpio_result;
 assert(!motor_busy);motor_busy=true;motor_end=now+200;edges++;return 0;
}
bool gl_actuator_collect(struct gl_actuator_result *r) {
 if(!motor_busy || now<motor_end)return false;
 motor_busy=false;edges++;*r=(struct gl_actuator_result){gpio_result,false,now};return true;
}
static void gl_board_status(bool level) {(void)level;}
static int gl_settings_load(struct gl_config *c,uint32_t *count,struct gl_can *can) {
 gl_config_default(c);gl_can_default(can);*count=0;
 if(fail_load)return fail_load;
 if(present)assert(gl_record_decode(c,count,can,record,sizeof(record)));
 return 0;
}
static int gl_settings_save(const struct gl_config *c,uint32_t count,const struct gl_can *can) {
 assert(lock_depth==1);
 assert(!state.trigger_active && now>=timer.until_ms && now>=flash_after_ms);
 save_calls++;
 if(fail_save)return -EIO;
 now+=save_delay;
 gl_record_encode(c,count,can,record);present=true;return 0;
}
static void record_boot_spray(int64_t now);
''' + init + api + counting + r'''
typedef struct {uint8_t seq;} zb_zcl_parsed_hdr_t;
static struct gl_action_history reset_history;
static bool duplicate(const zb_zcl_parsed_hdr_t *h) {return gl_action_seen(&reset_history,0,h->seq,now);}
static void remember(const zb_zcl_parsed_hdr_t *h) {gl_action_remember(&reset_history,0,h->seq,now);}
''' + execute + r'''
static void flush(void) {
 k_mutex_lock(&state_lock,K_FOREVER);flush_settings(now);k_mutex_unlock(&state_lock);
}
static void reset_ram(void) {
 memset(&state,0,sizeof(state));memset(&timer,0,sizeof(timer));
 boot_spray_counted=storage_loaded=trigger_released=storage_dirty=false;
 save_retry=flash_after_ms=0;manual_active=false;
 pending_can_token=0;reset_skip_trigger=false;
 memset(&reset_history,0,sizeof(reset_history));gpio_result=0;
}
static void preload(bool enabled,uint32_t count,uint32_t used) {
 struct gl_config c={.enabled=enabled,.interval_minutes=1};
 struct gl_can can={.capacity=2400,.tracking=true,.used=used,.reset_token=1};
 gl_record_encode(&c,count,&can,record);present=true;
}
static void begin_manual(void) {
 assert(!gl_controller_manual(true));
 state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(state.trigger_active && !drive_trigger(true,now));
}
static void finish_pulse(void) {
 now+=200;state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(!state.trigger_active && !drive_trigger(false,now));
}
static void reset_write(uint8_t seq,bool value) {
 zb_zcl_parsed_hdr_t h={.seq=seq};
 struct gl_native_op op={.kind=GL_NATIVE_RESET,.value=value};
 assert(!execute(&op,&h));
}
static void test_pending_can(void) {
 boot_account=false;preload(false,100,12);now+=100000;reset_ram();assert(!gl_controller_init());
 int saves=save_calls;int64_t deadline=timer.next_ms;
 reset_write(1,true);assert(state.reset_active && state.can.used==12 && state.spray_count==100);
 assert(timer.next_ms==deadline && !storage_dirty && save_calls==saves);
 now+=30000;flush();assert(state.reset_active && save_calls==saves);
 reset_write(2,false);assert(!state.reset_active && state.can.used==12);
 reset_write(1,true);assert(!state.reset_active); /* Delayed ON cannot undo cancellation. */
 begin_manual();finish_pulse();assert(state.can.used==13 && state.spray_count==101);

 /* Arming before HIGH includes even an already queued, not-yet-started pulse. */
 assert(!gl_controller_manual(true));reset_write(3,true);reset_write(3,true);
 assert(state.reset_active && state.can.used==13);
 state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(state.trigger_active && !drive_trigger(true,now));finish_pulse();
 assert(!state.reset_active && state.can.used==1 && state.can.reset_token==2 && state.spray_count==102);
 reset_write(3,true);assert(!state.reset_active); /* Completion retry cannot re-arm. */
 reset_write(4,true);reset_write(2,false);assert(state.reset_active); /* Old OFF cannot cancel a new arm. */
 reset_write(5,false);assert(!state.reset_active);
 begin_manual();finish_pulse();assert(state.can.used==2 && state.can.reset_token==2);

 /* ON during HIGH waits for the next pulse. Cancel/re-arm and repeated ON
    during the same pulse must keep excluding that pulse. */
 begin_manual();reset_write(6,true);reset_write(7,true);
 reset_write(8,false);reset_write(9,true);
 finish_pulse();assert(state.reset_active && state.can.used==3 && state.can.reset_token==2);
 assert(!gl_controller_set_enabled(true));now=timer.next_ms;
 state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(state.trigger_active && !drive_trigger(true,now));
 uint32_t lifetime=state.spray_count;
 finish_pulse();assert(!state.reset_active && state.can.used==1 && state.can.reset_token==3);
 assert(state.spray_count==lifetime+1 && flash_after_ms==now+20000);

 /* Completion is saved after the motor holdoff; failed persistence retains
    the committed RAM reset and retries the same record without another reset. */
 saves=save_calls;now=flash_after_ms-1;flush();assert(save_calls==saves);
 now++;fail_save=true;flush();assert(state.storage_fault && storage_dirty && state.can.used==1);
 fail_save=false;now=save_retry;flush();assert(!state.storage_fault && !storage_dirty);
 struct gl_config cfg;struct gl_can can;uint32_t count;
 assert(gl_record_decode(&cfg,&count,&can,record,sizeof(record)));
 assert(can.used==1 && can.reset_token==3 && count==state.spray_count);

 /* Failed GPIO completion leaves the old counter and request intact. */
 assert(!gl_controller_set_enabled(false));reset_write(10,true);begin_manual();
 lifetime=state.spray_count;now+=200;state.trigger_active=false;gpio_result=-EIO;
 assert(!drive_trigger(false,now) && state.reset_active && state.can.used==1);
 assert(state.spray_count==lifetime);
 gpio_result=0;assert(!drive_trigger(false,now));
 assert(state.reset_active && state.spray_count==lifetime);
 begin_manual();finish_pulse();
 assert(!state.reset_active && state.can.used==1 && state.can.reset_token==4);
 now=flash_after_ms;flush();

 /* A pending request is RAM-only. Reboot cancels it before startup accounting. */
 saves=save_calls;assert(!gl_controller_can_reset(true));assert(state.reset_active && !storage_dirty);
 boot_account=true;reset_ram();assert(!gl_controller_init());
 assert(!state.reset_active && !pending_can_token && state.can.used==2 && state.can.reset_token==4);
 assert(save_calls==saves);

 /* First registration is deferred too: unknown remaining stays unknown until spray. */
 boot_account=false;now+=100000;reset_ram();present=false;assert(!gl_controller_init());
 assert(!gl_controller_can_reset(true));assert(!state.can.tracking && state.reset_active);
 begin_manual();finish_pulse();assert(state.can.tracking && state.can.used==1 && !state.reset_active);
 fail_load=-EIO;now+=100000;reset_ram();assert(!gl_controller_init());
 assert(gl_controller_can_reset(true)==-EIO && !state.reset_active);
 assert(!gl_controller_can_reset(false));fail_load=0;
}
int main(void) {
 /* The assumed boot motor cycle never writes application flash. */
 now=100;reset_ram();assert(!gl_controller_init());
 assert(state.config.enabled && state.spray_count==1 && storage_dirty);
 assert(state.last_spray_ms==100 && timer.next_ms==3600100 && !timer.until_ms);
 assert(!save_calls && !edges && !state.storage_fault);
 record_boot_spray(101);assert(state.spray_count==1 && flash_after_ms==20100);
 now=20099;flush();assert(!save_calls);
 now=20100;fail_save=true;flush();assert(save_calls==1 && state.storage_fault && storage_dirty);
 assert(save_retry==80100);
 now=80099;fail_save=false;flush();assert(save_calls==1);
 now=80100;flush();assert(save_calls==2 && !state.storage_fault && !storage_dirty);

 /* Saved OFF and can tracking survive startup; busy writes coalesce in RAM. */
 preload(false,42,9);now=100000;reset_ram();assert(!gl_controller_init());
 assert(!state.config.enabled && state.spray_count==43 && state.can.used==10);
 int before=save_calls;
 assert(!gl_controller_set_interval(2));assert(!gl_controller_can_capacity(3000));
 assert(storage_dirty && save_calls==before);
 now=119999;flush();assert(save_calls==before);
 now=120000;flush();assert(save_calls==before+1 && !storage_dirty);
 struct gl_config restored;struct gl_can restored_can;uint32_t restored_count;
 assert(gl_record_decode(&restored,&restored_count,&restored_can,record,sizeof(record)));
 assert(!restored.enabled && restored.interval_minutes==2 && restored_can.capacity==3000);
 assert(restored_count==43 && restored_can.used==10);

 /* Idle saves retain failure/rollback semantics; overdue ON starts after saving. */
 now=state.last_spray_ms+120001;fail_save=true;
 assert(gl_controller_set_enabled(true)==-EIO && !state.config.enabled && !timer.until_ms);
 fail_save=false;save_delay=500;int64_t before_save=now;
 assert(!gl_controller_set_enabled(true));save_delay=0;
 assert(now==before_save+500 && timer.until_ms==now+200);
 int64_t until=timer.until_ms;assert(!gl_controller_set_enabled(true));assert(timer.until_ms==until);
 state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(state.trigger_active && !drive_trigger(true,now));before=save_calls;

 /* Configuration, capacity, reset, and counters cannot prolong HIGH with flash. */
 now+=100;save_delay=500;
 assert(!gl_controller_set_enabled(false));assert(!gl_controller_set_interval(1));
 assert(!gl_controller_can_capacity(4000));assert(!gl_controller_can_reset(true));
 assert(!gl_controller_can_reset(true));
 assert(now==until-100 && save_calls==before && timer.until_ms==until);
 assert(state.can.used==10 && state.can.reset_token==1 && state.reset_active && storage_dirty);
 save_delay=0;
 now=until;state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(!state.trigger_active && !drive_trigger(false,now));
 assert(state.spray_count==44 && state.can.used==11 && state.reset_active && save_calls==before);
 assert(flash_after_ms==now+20000);
 flush();assert(save_calls==before);

 /* A new spray extends the motor window; save the latest combined state once. */
 now+=1000;assert(!gl_controller_manual(true));
 state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(state.trigger_active && !drive_trigger(true,now));
 now+=200;
 assert(!gl_controller_manual(true)); /* Expired timer, but LOW not serviced yet. */
 assert(timer.until_ms==now);
 state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(!state.trigger_active && !drive_trigger(false,now));
 assert(state.can.used==1 && state.can.reset_token==2 && !state.reset_active);
 int64_t safe_at=now+20000;assert(flash_after_ms==safe_at);
 assert(!gl_controller_set_interval(3));
 now=safe_at-1;flush();assert(save_calls==before);
 now=safe_at;flush();assert(save_calls==before+1 && !storage_dirty);
 assert(gl_record_decode(&restored,&restored_count,&restored_can,record,sizeof(record)));
 assert(!restored.enabled && restored.interval_minutes==3 && restored_count==45);
 assert(restored_can.capacity==4000 && restored_can.used==1 && restored_can.reset_token==2);

 /* A physical OFF during a native interval update stays OFF. */
 assert(!gl_controller_set_enabled(true));
 struct gl_native_op op={.kind=GL_NATIVE_INTERVAL,.value=4};zb_zcl_parsed_hdr_t h={0};
 interleave_off=true;assert(!execute(&op,&h));
 assert(!state.config.enabled && state.config.interval_minutes==4);
 assert(gl_controller_set_interval(0)==-EINVAL);
 assert(gl_controller_set_interval(1441)==-EINVAL);
 assert(gl_controller_can_capacity(0)==-EINVAL);
 assert(!gl_controller_can_reset(false));

 /* Interval edits keep elapsed time, including the observed 58-minute case.
    OFF -> ON still waits a fresh interval when the last spray is recent. */
 now+=300000;assert(!gl_controller_set_enabled(true));
 state.last_spray_ms=now;
 int64_t last=now;
 now=last+48*60000+22000;assert(!gl_controller_set_interval(57));
 assert(timer.next_ms==last+57*60000);
 now=last+50*60000+2000;assert(!gl_controller_set_interval(58));
 assert(timer.next_ms==last+58*60000);
 assert(!gl_timer_update(&timer,&state.config,last+58*60000-1,200));
 now=last+58*60000;state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(state.trigger_active && !drive_trigger(true,now));
 now+=200;state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(!state.trigger_active && !drive_trigger(false,now));
 assert(timer.next_ms==now+58*60000);

 /* Shortening below elapsed time requests one spray; rapid edits preserve HIGH. */
 last=now;now=last+55*60000;assert(!gl_controller_set_interval(50));
 assert(timer.next_ms==last+50*60000);
 state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(state.trigger_active && !drive_trigger(true,now));
 until=timer.until_ms;before=save_calls;
 for(unsigned i=0;i<10;i++) {
  now+=10;assert(!gl_controller_set_interval(i%2 ? 50 : 60));
  assert(timer.until_ms==until && save_calls==before);
 }
 now=until;state.trigger_active=gl_timer_update(&timer,&state.config,now,200);
 assert(!state.trigger_active && !drive_trigger(false,now));
 assert(timer.next_ms==now+50*60000);
 assert(!gl_timer_update(&timer,&state.config,now+1,200));

 /* Missing motor estimate starts with unknown age and no counter writes. */
 boot_account=false;now+=100000;reset_ram();before=save_calls;
 assert(!gl_controller_init() && state.last_spray_ms==-1 && save_calls==before);
 assert(!gl_controller_set_enabled(true));assert(!timer.until_ms);
 /* Saturation never wraps, and corrupt settings need an explicit repair. */
 boot_account=true;preload(false,UINT32_MAX,UINT32_MAX);now+=100000;reset_ram();
 assert(!gl_controller_init() && state.spray_count==UINT32_MAX && state.can.used==UINT32_MAX);
 fail_load=-EINVAL;now+=100000;reset_ram();assert(!gl_controller_init());
 assert(state.storage_fault && !storage_loaded && !storage_dirty);
 assert(!gl_controller_set_enabled(false));assert(storage_dirty && !storage_loaded);
 fail_load=0;now=flash_after_ms;flush();assert(storage_loaded && !state.storage_fault && !storage_dirty);
 assert(wakes>0 && !lock_depth);
 /* A fresh test board without OEM accounting still persists the install marker. */
 boot_account=false;present=false;now+=100000;reset_ram();before=save_calls;
 assert(!gl_controller_init() && storage_dirty && !state.spray_count && state.last_spray_ms==-1);
 flush();assert(present && save_calls==before+1 && !storage_dirty);
 test_pending_can();
 /* A manual request cannot expire while the controller is delayed. */
 boot_account=false;preload(false,200,20);now+=100000;reset_ram();assert(!gl_controller_init());
 assert(!gl_controller_manual(true) && spray_pending);
 int64_t pending_until=timer.until_ms;before=save_calls;now+=1000;
 assert(!gl_controller_manual(true) && timer.until_ms==pending_until);
 storage_dirty=true;flush();assert(save_calls==before && spray_pending);
 assert(!drive_trigger(spray_pending,now) && !spray_pending && trigger_released);
 finish_pulse();assert(state.spray_count==201 && state.can.used==21);
 return 0;
}
'''
    cfile = tmp_path / 'oem_todos.c'
    exe = tmp_path / 'oem_todos.exe'
    cfile.write_text(code)
    subprocess.run([str(ROOT / '.test-tools/ziglang/zig.exe'), 'cc', '-std=c11',
                    '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'src'),
                    str(cfile), str(ROOT / 'src/app/core.c'),
                    str(ROOT / 'src/zigbee/native_protocol.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
