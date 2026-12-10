"""Exercise actual local-pair cleanup and interrupted-attempt filtering."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).parents[1]


def test_runtime_pair_reset_cleans_previous_attempt_without_reboot(tmp_path):
    source = (ROOT / 'src/zigbee/zigbee_device.c').read_text()
    gate = source[source.index('static bool consume_pair_interruption('):
                  source.index('void zboss_signal_handler(')]
    pair = source[source.index('static void pair('):source.index('void gl_zigbee_pair(')]
    harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t zb_uint8_t;
typedef int zb_ret_t, zb_zdo_app_signal_type_t;
#define ARG_UNUSED(x) ((void)(x))
#define RET_INTERRUPTED -73
#define ZB_BDB_SIGNAL_STEERING 10
#define ZB_BDB_SIGNAL_TC_REJOIN_DONE 11
#define LOG_INF(...) ((void)0)
static bool local_pair_pending, pair_interrupted_expected, active=true;
static bool join_guard_armed=true, join_cancel_pending=true;
static int64_t fast_poll_until_ms=500000;
static int link_ready=1, publish_pending=1, fast_poll_remaining_ms=30000, rejoin_policy;
static unsigned aborts, cancels, turbo_stops, metadata_resets, pauses, policy_calls, resets;
static unsigned char paused_reports[6], action_history[16];
static void atomic_clear(int *p) {*p=0;}
static bool zigbee_network_join_commissioning_active(void) {return active;}
static void zigbee_network_rejoin_abort(void) {aborts++;active=false;}
static void join_window_expired(uint8_t n) {(void)n;}
static void fast_poll_expired(uint8_t n) {(void)n;}
static int cancel(void (*cb)(uint8_t),int n) {(void)cb;(void)n;cancels++;return 0;}
#define ZB_SCHEDULE_APP_ALARM_CANCEL cancel
static void zb_zdo_pim_turbo_poll_continuous_leave(uint8_t n) {(void)n;turbo_stops++;}
static void metadata_reset(void) {assert(aborts && !link_ready);metadata_resets++;}
static void pause_reporting(void) {assert(!link_ready);pauses++;}
static void gl_rejoin_reset(int *p) {*p=0;}
static void apply_receiver_policy(void) {policy_calls++;}
static void zb_bdb_reset_via_local_action(uint8_t n) {
 assert(!n && local_pair_pending && !active && !join_guard_armed && !join_cancel_pending);
 assert(!fast_poll_until_ms && !fast_poll_remaining_ms && !publish_pending);
 assert(metadata_resets==1 && pauses==1 && policy_calls==1);
 for(unsigned i=0;i<sizeof(paused_reports);i++)assert(!paused_reports[i]);
 for(unsigned i=0;i<sizeof(action_history);i++)assert(!action_history[i]);
 resets++;
}
''' + gate + pair + r'''
int main(void) {
 memset(paused_reports,9,sizeof(paused_reports));memset(action_history,8,sizeof(action_history));
 pair(0);assert(resets==1 && aborts==1 && cancels==2 && turbo_stops==1 && pair_interrupted_expected);
 pair(0);assert(resets==1 && aborts==1); /* Coalesce another long hold while reset is pending. */
 assert(!consume_pair_interruption(ZB_BDB_SIGNAL_STEERING,-1));
 assert(!consume_pair_interruption(99,RET_INTERRUPTED));
 assert(pair_interrupted_expected);
 assert(consume_pair_interruption(ZB_BDB_SIGNAL_STEERING,RET_INTERRUPTED));
 assert(!pair_interrupted_expected);
 assert(!consume_pair_interruption(ZB_BDB_SIGNAL_STEERING,RET_INTERRUPTED));
 pair_interrupted_expected=true;
 assert(consume_pair_interruption(ZB_BDB_SIGNAL_TC_REJOIN_DONE,RET_INTERRUPTED));
 return 0;
}
'''
    cfile=tmp_path/'pair.c';exe=tmp_path/'pair.exe';cfile.write_text(harness)
    subprocess.run([str(ROOT/'.test-tools/ziglang/zig.exe'),'cc','-std=c11','-Wall',
                    '-Wextra','-Werror',str(cfile),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
