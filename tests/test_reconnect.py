"""Verify stale NWK membership does not block application reconnect windows."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).parents[1]


def test_partially_joined_reconnect_is_tracked_and_bounded(tmp_path):
    source = (ROOT / 'src/zigbee/zigbee_device.c').read_text()
    reconnect = source[source.index('static void request_reconnect('):
                       source.index('static void heartbeat(')]
    code = r'''
#include <assert.h>
#include "app/core.h"
static int link_ready;
static bool local_pair_pending,active,joined,accept=true;
static unsigned helper_calls,aborts,starts,guards;
#define ZB_JOINED() joined
#define ZB_BDB_NETWORK_STEERING 2
#define LOG_WRN(...) ((void)0)
static int atomic_get(int *p) {return *p;}
static bool zigbee_network_join_commissioning_active(void) {return active;}
static void zigbee_network_join_commissioning_set_active(bool v) {active=v;}
static void user_input_indicate(void) {helper_calls++;assert(!joined);}
static void zigbee_network_rejoin_abort(void) {assert(!active);aborts++;}
static bool bdb_start_top_level_commissioning(unsigned mask) {
 assert(mask==ZB_BDB_NETWORK_STEERING && active);starts++;return accept;
}
static void watch_join_window(void) {guards++;}
''' + reconnect + r'''
int main(void) {
 link_ready=1;request_reconnect();assert(!starts && !helper_calls);
 link_ready=0;local_pair_pending=true;request_reconnect();assert(!starts && !helper_calls);
 local_pair_pending=false;active=true;request_reconnect();assert(!starts && !helper_calls);
 active=false;request_reconnect();assert(helper_calls==1 && !starts);
 joined=true;request_reconnect();assert(starts==1 && aborts==1 && guards==1 && active);
 request_reconnect();assert(starts==1); /* Never overlap an active scan. */
 active=false;accept=false;request_reconnect();
 assert(starts==2 && aborts==2 && guards==2 && !active && joined);
 /* Rejected attempts still consume a bounded backoff window. */
 struct gl_rejoin_policy policy={0};
 assert(!gl_rejoin_due(&policy,false,false,0,120000));
 for(int64_t now=30000;now<=7200000;now+=30000) {
  if(gl_rejoin_due(&policy,false,active,now,120000))request_reconnect();
 }
 unsigned attempts=starts;assert(attempts>2 && attempts<10);
 assert(!gl_rejoin_due(&policy,false,false,86400000,120000));
 assert(starts==attempts && joined); /* Credentials/membership were not erased. */
 gl_rejoin_reset(&policy);accept=true;
 request_reconnect();assert(starts==attempts+1 && active);
 return 0;
}
'''
    src = tmp_path / 'reconnect.c'
    exe = tmp_path / 'reconnect.exe'
    src.write_text(code)
    subprocess.run([str(ROOT / '.test-tools/ziglang/zig.exe'), 'cc', '-std=c11',
                    '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'src'),
                    str(src), str(ROOT / 'src/app/core.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
