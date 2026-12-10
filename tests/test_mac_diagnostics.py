"""Verify passive MAC wrappers preserve every SDK call and classify legacy polls."""
from pathlib import Path
import subprocess
ROOT=Path(__file__).parents[1]
def test_mac_observers_forward_unchanged(tmp_path):
    (tmp_path/'zephyr/sys').mkdir(parents=True)
    (tmp_path/'zboss_api.h').write_text('#include <stdint.h>\ntypedef uint8_t zb_uint8_t;typedef uint32_t zb_time_t;typedef uint8_t zb_bool_t;\n')
    (tmp_path/'zb_macll.h').write_text('')
    (tmp_path/'zb_transceiver.h').write_text('')
    (tmp_path/'zephyr/sys/atomic.h').write_text('typedef int atomic_t;typedef int atomic_val_t;\nstatic inline int atomic_inc(atomic_t*p){return (*p)++;}\nstatic inline int atomic_get(const atomic_t*p){return *p;}\nstatic inline int atomic_set(atomic_t*p,int v){int old=*p;*p=v;return old;}\nstatic inline int atomic_clear(atomic_t*p){return atomic_set(p,0);}\n')
    (tmp_path/'zephyr/kernel.h').write_text('#include <stdint.h>\nextern uint32_t test_now;static inline uint32_t k_uptime_get_32(void){return test_now;}\n')
    source=r"""
#include <assert.h>
#include "zboss_api.h"
#include "mac_diagnostics.h"
static int tx_calls,done_calls,failed_calls;
uint32_t test_now=100;
static zb_bool_t result=1;
static uint8_t *seen_frame,*seen_ack,seen_wait,seen_channel,seen_error;
static uint32_t seen_at;
zb_bool_t __real_zb_trans_transmit(uint8_t wait,uint32_t at,uint8_t*f,uint8_t ch) {
 tx_calls++;seen_wait=wait;seen_at=at;seen_frame=f;seen_channel=ch;return result;
}
void __real_zb_macll_transmitted_raw(uint8_t*f) {done_calls++;seen_ack=f;}
void __real_zb_macll_transmit_failed(uint8_t e) {failed_calls++;seen_error=e;}
zb_bool_t __wrap_zb_trans_transmit(uint8_t,uint32_t,uint8_t*,uint8_t);
void __wrap_zb_macll_transmitted_raw(uint8_t*);
void __wrap_zb_macll_transmit_failed(uint8_t);
int main(void) {
 uint8_t poll[]={12,0x63,0x88,7,0x19,0x6a,0,0,0x41,0x89,4,0,0};
 assert(gl_mac_is_data_request(poll));
 uint8_t ack[]={5,0x12,0,7,0,0};
 assert(__wrap_zb_trans_transmit(9,123,poll,25)==1);
 assert(tx_calls==1 && seen_wait==9 && seen_at==123 && seen_frame==poll && seen_channel==25);
 __wrap_zb_macll_transmitted_raw(ack);assert(done_calls==1 && seen_ack==ack);
 result=0;assert(__wrap_zb_trans_transmit(8,456,poll,24)==0 && tx_calls==2);
 __wrap_zb_macll_transmit_failed(2);assert(failed_calls==1 && seen_error==2);
 __wrap_zb_macll_transmitted_raw(0);assert(done_calls==2 && !seen_ack);
 struct gl_mac_stats s;gl_mac_stats_snapshot(&s);
 assert(s.tx==2 && s.polls==2 && s.rejected==1 && s.done==2 && s.ack==1 && s.pending==1 && s.failed==1 && s.last_error==2);
 assert(s.poll_done==1 && s.poll_failed==0 && s.poll_ack_seen && s.poll_ack_age_ms==0);
 /* A rejected second request must not steal the outstanding poll's callback. */
 result=1;test_now=5100;__wrap_zb_trans_transmit(0,0,poll,25);
 result=0;__wrap_zb_trans_transmit(0,0,poll,25);
 __wrap_zb_macll_transmit_failed(4);
 gl_mac_stats_snapshot(&s);
 assert(s.poll_failed==1 && s.poll_failure_streak==1 && s.poll_failure_max==1);
 result=1;test_now=10100;__wrap_zb_trans_transmit(0,0,poll,25);
 __wrap_zb_macll_transmit_failed(4);
 gl_mac_stats_snapshot(&s);assert(s.poll_failed==2 && s.poll_failure_max==2);
 test_now=15100;__wrap_zb_trans_transmit(0,0,poll,25);
 __wrap_zb_macll_transmitted_raw(ack);
 test_now=17100;gl_mac_stats_snapshot(&s);
 assert(s.poll_failure_streak==0 && s.poll_failure_max==2 && s.poll_gap_max_ms==5000 && s.poll_ack_age_ms==2000);
 poll[1]|=8;assert(!gl_mac_is_data_request(poll)); /* Security header is not parsed. */
 poll[1]&=~8;poll[2]=0xa8;assert(!gl_mac_is_data_request(poll)); /* 2015 format is not guessed. */
 poll[2]=0x88;poll[0]=3;assert(!gl_mac_is_data_request(poll));
 assert(!gl_mac_is_data_request(0));
 return 0;
}
"""
    src=tmp_path/'mac.c';exe=tmp_path/'mac.exe';src.write_text(source)
    subprocess.run([str(ROOT/'.test-tools/ziglang/zig.exe'),'cc','-std=c11','-Wall','-Wextra','-Werror','-I'+str(tmp_path),'-I'+str(ROOT/'src/zigbee'),str(src),str(ROOT/'src/zigbee/mac_diagnostics.c'),str(ROOT/'src/zigbee/mac_frame.c'),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
