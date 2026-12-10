"""Run the real actuator/FSM with a deterministic kernel timer and GPIO model."""
from pathlib import Path
import subprocess

import pytest

ROOT = Path(__file__).parents[1]

# Model timer scheduling and physical RTC separately. announce_late() deliberately
# reproduces Zephyr's backdated callback uptime, which an ordinary fake clock
# would miss and which previously allowed dead time to collapse after delays.
KERNEL = r'''
#ifndef TEST_KERNEL_H
#define TEST_KERNEL_H
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define IS_ENABLED(x) (x)
#define ARG_UNUSED(x) ((void)(x))
#define MAX(a,b) ((a)>(b)?(a):(b))
#define K_MSEC(x) (x)
#define K_NO_WAIT 0
#define K_TIMEOUT_ABS_TICKS(x) (-(int64_t)(x)-1)
#define BUILD_ASSERT(x, message) _Static_assert(x, message)
#define CONFIG_NRF_RTC_TIMER 1
#define CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC 1000
#define CONFIG_SYS_CLOCK_TICKS_PER_SEC 1000
static int64_t now, real_time=-1;
static int lock_depth;
static inline int64_t k_uptime_get(void) {return now;}
static int64_t k_ticks_to_ms_floor64(int64_t ticks) {return ticks;}
struct k_spinlock {int unused;};
typedef int k_spinlock_key_t;
static int k_spin_lock(struct k_spinlock *l) {(void)l;assert(!lock_depth);lock_depth++;return 0;}
static void k_spin_unlock(struct k_spinlock *l,int k) {(void)l;(void)k;assert(lock_depth==1);lock_depth--;}
struct k_timer {void (*cb)(struct k_timer *);int64_t due;bool active;};
#define K_TIMER_DEFINE(name,fn,stop) struct k_timer name={fn,0,false}
static void k_timer_start(struct k_timer *t,int64_t delay,int period) {(void)period;t->due=delay<0?-delay-1:now+delay;t->active=true;}
static void k_timer_stop(struct k_timer *t) {t->active=false;}
#endif
'''


@pytest.mark.parametrize('bridge', [False, True])
def test_real_actuator_sequence_faults_and_retries(tmp_path, bridge):
    includes = tmp_path / 'zephyr'
    includes.mkdir()
    (includes / 'kernel.h').write_text(KERNEL)
    rtc = includes / 'drivers/timer'
    rtc.mkdir(parents=True)
    (rtc / 'nrf_rtc_timer.h').write_text(
        'static uint64_t z_nrf_rtc_timer_read(void) {return real_time<0?now:real_time;}')
    source = r'''
#define GLADE_BOARD_PINS_H
#include <errno.h>
#include <zephyr/kernel.h>
static uint8_t outputs;
static int gpio_fail,prepare_fail,adc_fail,adc_reads,notices;
static uint16_t voltage=2400;
static int gl_board_motor(uint8_t v) {if(gpio_fail){gpio_fail--;return -EIO;}outputs=v;return 0;}
static int gl_board_motor_prepare(void) {if(prepare_fail)return -EIO;outputs=0;return 0;}
int gl_battery_read(uint16_t *mv) {adc_reads++;*mv=voltage;return adc_fail;}
static void notified(void) {assert(!lock_depth);notices++;}
''' + '#include "' + (ROOT / 'src/app/actuator.c').as_posix() + '"\n' + r'''
static void at(int64_t time) {
 assert(time>=now);now=time;
 if(phase_timer.active && phase_timer.due<=now) {phase_timer.active=false;phase_timer.cb(&phase_timer);}
 if(cutoff_timer.active && cutoff_timer.due<=now) {cutoff_timer.active=false;cutoff_timer.cb(&cutoff_timer);}
}
/* Pinned Zephyr semantics: callbacks see scheduled uptime; RTC sees wall time. */
static void announce_late(int64_t wall) {
 real_time=wall;
 for(;;) {
  struct k_timer *t=phase_timer.active?&phase_timer:NULL;
  if(cutoff_timer.active && (!t || cutoff_timer.due<t->due))t=&cutoff_timer;
  if(!t || t->due>wall)break;
  now=t->due;t->active=false;t->cb(t);
 }
 now=wall;real_time=-1;
}
static void finish_cycle(void) {
 while(phase_timer.active)at(phase_timer.due);
}
int main(void) {
 struct gl_actuator_result r;
 assert(!gl_actuator_init(notified) && !outputs && !gl_actuator_busy());
 if(CONFIG_GLADE_MX1508) {
  voltage=1999;assert(gl_actuator_start(true)==-EAGAIN && !outputs && !gl_actuator_busy());
  adc_fail=-EIO;assert(gl_actuator_start(false)==-EIO && !outputs);adc_fail=0;
  voltage=2000;assert(!gl_actuator_start(true) && outputs==2);
  assert(gl_actuator_start(false)==-EBUSY);
  at(29);assert(outputs==2 && !gl_actuator_collect(&r));
  at(30);assert(!outputs && gl_actuator_busy());
  assert(gl_actuator_start(false)==-EBUSY); /* completion must first be consumed */
  assert(gl_actuator_collect(&r) && !r.status && r.positioning && r.finished_ms==30);
  assert(!gl_actuator_busy());
 }
 int reads=adc_reads;
 assert(!gl_actuator_start(false));
 assert(gl_actuator_start(false)==-EBUSY);
 int64_t start=now;
 if(CONFIG_GLADE_MX1508) {
  assert(!outputs);at(start+9);assert(!outputs);
  at(start+10);assert(outputs==1);
  at(start+359);assert(outputs==1);
  at(start+360);assert(outputs==3);
  at(start+1609);assert(outputs==3);
  at(start+1610);assert(!outputs);
  at(start+1619);assert(!outputs);
  at(start+1620);assert(outputs==2);
  at(start+1819);assert(outputs==2);
  at(start+1820);assert(!outputs);
  assert(adc_reads==reads+1);
 } else {
  assert(outputs==1);at(start+199);assert(outputs==1);
  at(start+200);assert(!outputs && adc_reads==reads);
 }
 assert(gl_actuator_collect(&r) && !r.status && !r.positioning && r.finished_ms==now);
 assert(!gl_actuator_collect(&r) && !gl_actuator_busy());
 /* Stop/reset path is safe and does not report a completed spray. */
 assert(!gl_actuator_start(false));gl_actuator_stop();
 assert(!outputs && !phase_timer.active && !cutoff_timer.active);
 assert(gl_actuator_collect(&r) && r.status==-ECANCELED);
 /* A failed GPIO initialization/start is retryable, without powered outputs. */
 prepare_fail=1;assert(gl_actuator_start(false)==-EIO && !outputs && !gl_actuator_busy());prepare_fail=0;
 gpio_fail=1;assert(gl_actuator_start(false)==-EIO && !outputs && !gl_actuator_busy());
 assert(!gl_actuator_start(false));
 gpio_fail=1;at(phase_timer.due);
 assert(!outputs && gl_actuator_collect(&r) && r.status==-EIO && !gl_actuator_busy());
 /* Simulate lost phase servicing; independent overall timeout turns outputs off. */
 assert(!gl_actuator_start(false));
 if(CONFIG_GLADE_MX1508)at(phase_timer.due);
 assert(outputs==1);
 now=cutoff_timer.due;cutoff_timer.active=false;cutoff_timer.cb(&cutoff_timer);
 assert(!outputs && !phase_timer.active);
 assert(gl_actuator_collect(&r) && r.status==-ETIMEDOUT);
 assert(!gl_actuator_start(false));finish_cycle();
 assert(!outputs && gl_actuator_collect(&r) && !r.status);
 /* Errors while forwarding, braking, coasting, or reversing all force idle. */
 for(int phase=0;phase<(CONFIG_GLADE_MX1508?5:1);phase++) {
  assert(!gl_actuator_start(false));
  for(int i=0;i<phase;i++)at(phase_timer.due);
  gpio_fail=1;at(phase_timer.due);
  assert(!outputs && gl_actuator_collect(&r) && r.status==-EIO && !gl_actuator_busy());
 }
 /* Late phase callbacks also abort rather than replaying expired motor phases. */
 assert(!gl_actuator_start(false));now=cutoff_timer.due;phase_timer.cb(&phase_timer);
 assert(!outputs && gl_actuator_collect(&r) && r.status==-ETIMEDOUT);
 if(CONFIG_GLADE_MX1508) {
  /* A delayed brake interrupt must retain the full coast and reverse times. */
  start=now;assert(!gl_actuator_start(false));at(start+10);at(start+360);
  assert(outputs==3);announce_late(start+1700);
  assert(!outputs && phase_timer.due==start+1710);
  at(start+1709);assert(!outputs);at(start+1710);assert(outputs==2);
  at(start+1909);assert(outputs==2);at(start+1910);
  assert(!outputs && gl_actuator_collect(&r) && !r.status && r.finished_ms==start+1910);
 }
 /* Even when the phase timer runs first, an expired real budget must abort. */
 start=now;assert(!gl_actuator_start(false));announce_late(start+3000);
 assert(!outputs && !phase_timer.active && !cutoff_timer.active);
 assert(gl_actuator_collect(&r) && r.status==-ETIMEDOUT && r.finished_ms==start+3000);
 assert(notices>=6 && !lock_depth);
 return 0;
}
'''
    cfile = tmp_path / 'actuator.c'
    exe = tmp_path / 'actuator.exe'
    cfile.write_text(source)
    defines = dict(GLADE_MX1508=int(bridge), GLADE_INITIAL_REVERSE_MS=30,
                   GLADE_FORWARD_MS=350, GLADE_BRAKE_MS=1250, GLADE_REVERSE_MS=200,
                   GLADE_DIRECTION_DEADTIME_MS=10, GLADE_TRIGGER_PULSE_MS=200,
                   GLADE_MOTOR_MIN_MV=2000)
    subprocess.run([str(ROOT / '.test-tools/ziglang/zig.exe'), 'cc', '-std=c11',
                    '-Wall', '-Wextra', '-Werror', '-I' + str(tmp_path),
                    '-I' + str(ROOT / 'src'), *[f'-DCONFIG_{k}={v}' for k, v in defines.items()],
                    str(cfile), str(ROOT / 'src/app/actuator_fsm.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def test_fsm_independent_custom_timings_and_disabled_positioning(tmp_path):
    source = r'''
#include <assert.h>
#include "app/actuator_fsm.h"
int main(void) {
 struct gl_motor_config c={.bridge=true,.clock_hz=1000,.initial_reverse_ms=0,.forward_ms=7,
                            .brake_ms=13,.reverse_ms=19,.deadtime_ms=3};
 struct gl_motor_fsm m={0};
 assert(!gl_motor_begin(&m,&c,true,0) && !m.outputs && m.phase==GL_MOTOR_IDLE);
 assert(gl_motor_begin(&m,&c,false,0) && m.deadline==3 && !m.outputs);
 assert(!gl_motor_begin(&m,&c,false,1) && m.deadline==3);
 assert(!gl_motor_advance(&m,&c,3) && m.outputs==1 && m.deadline==10);
 assert(!gl_motor_advance(&m,&c,10) && m.outputs==3 && m.deadline==23);
 assert(!gl_motor_advance(&m,&c,23) && !m.outputs && m.deadline==26);
 assert(!gl_motor_advance(&m,&c,26) && m.outputs==2 && m.deadline==45);
 assert(gl_motor_advance(&m,&c,45)==1 && !m.outputs && m.phase==GL_MOTOR_IDLE);
 c.initial_reverse_ms=37;
 assert(gl_motor_begin(&m,&c,true,100) && m.outputs==2 && m.deadline==137);
 assert(gl_motor_advance(&m,&c,137)==1 && !m.outputs && m.positioning);
 /* RTC durations round up, and absolute time survives the 32-bit tick wrap. */
 c.clock_hz=32768;c.deadtime_ms=10;
 int64_t base=INT64_C(1)<<33;
 assert(gl_motor_begin(&m,&c,false,base) && m.deadline==base+328);
 assert(!gl_motor_advance(&m,&c,base+327) && !m.outputs);
 assert(!gl_motor_advance(&m,&c,base+328) && m.outputs==1);
 assert(m.deadline==base+328+230); /* ceil(7 ms * 32768 Hz) */
 gl_motor_off(&m);
 return 0;
}
'''
    cfile = tmp_path / 'timings.c'
    exe = tmp_path / 'timings.exe'
    cfile.write_text(source)
    subprocess.run([str(ROOT / '.test-tools/ziglang/zig.exe'), 'cc', '-std=c11',
                    '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'src'),
                    str(cfile), str(ROOT / 'src/app/actuator_fsm.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
