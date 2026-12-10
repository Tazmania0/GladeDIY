"""Exercise the actual SDK metadata queue under buffer pressure."""
from pathlib import Path
import subprocess
ROOT = Path(__file__).parents[1]

def test_metadata_waits_for_buffers_and_completes_all_fields(tmp_path):
    source = (ROOT / "src/zigbee/zigbee_device.c").read_text()
    start = source.index("static struct metadata_target {")
    end = source.index("static void write_response_sent(", start)
    response_end = source.index("static zb_uint8_t endpoint_handler(", end)
    harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "native_protocol.h"
typedef uint8_t zb_uint8_t;
typedef uint16_t zb_uint16_t;
typedef uint32_t zb_uint32_t;
typedef int zb_ret_t;
typedef struct {int status;} zb_zcl_command_send_status_t;
static zb_zcl_command_send_status_t send_status;
#define ZB_BUF_GET_PARAM(buf,type) ((void)(buf),(type*)&send_status)
#define LOG_WRN(...) ((void)0)
typedef union {uint16_t addr_short;} zb_addr_u;
typedef struct {
 unsigned cluster_id,cmd_id,is_common_command;
 struct {struct {struct {unsigned addr_type; union {uint16_t short_addr;} u;} source;
 unsigned src_endpoint, dst_endpoint;} common_data;} addr_data;
} zb_zcl_parsed_hdr_t;
struct analog {float min,max,resolution,value; uint16_t units; unsigned char description[40];};
typedef struct {uint8_t type;void *data_p;} zb_zcl_attr_t;
#define ZB_ZCL_CLUSTER_SERVER_ROLE 1
#define ZB_ZCL_ATTR_TYPE_CHAR_STRING 0x42
#define ARG_UNUSED(x) ((void)(x))
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
static float value=100000;
static uint16_t units=95;
static unsigned char description[]={4,'t','e','s','t'}, boolean=1;
static zb_zcl_attr_t desc;
static zb_zcl_attr_t *zb_zcl_get_attr_desc_a(unsigned ep,unsigned cluster,unsigned role,unsigned attr) {
 (void)ep;(void)role;
 if(cluster==0) {
   desc.type=attr==0x4000 || attr==6 ? 0x42 : 0x20;
   desc.data_p=desc.type==0x42 ? (void*)description : (void*)&boolean;
   return &desc;
 }
 desc.type=attr==0x1c ? 0x42 : (attr==0x75 ? 0x31 : (cluster>=15 ? 0x10 : 0x39));
 desc.data_p=attr==0x1c ? (void*)description : (attr==0x75 ? (void*)&units : (cluster>=15 ? (void*)&boolean : (void*)&value));
 return &desc;
}
static unsigned zb_zcl_get_attribute_size(unsigned type,void *ptr) {
 (void)ptr;return type==0x39 ? 4 : (type==0x31 ? 2 : 1);
}
static int link_ready=1, requests, sends, freed, request_result, send_result;
static unsigned attributes[128], endpoints[128], clusters[128];
static void (*pending)(uint8_t,uint16_t);
static uint16_t pending_ep;
static void (*alarm)(uint8_t);
static void (*confirmation)(uint8_t);
static uint8_t alarm_ep;
static unsigned char packet[100];
#define RET_OK 0
#define ZB_ZCL_ADDR_TYPE_SHORT 2
#define ZB_APS_ADDR_MODE_16_ENDP_PRESENT 2
#define ZB_MILLISECONDS_TO_BEACON_INTERVAL(x) (x)
#define ZB_ZCL_GET_SEQ_NUM() 7
#define ZB_ZCL_START_PACKET(out) ((void)(out),packet)
#define ZB_ZCL_PACKET_PUT_DATA8(p,v) (*(p)++=(v))
#define ZB_ZCL_PACKET_PUT_DATA16_VAL(p,v) do {uint16_t n=(v);memcpy(p,&n,2);p+=2;} while(0)
#define ZB_ZCL_PACKET_PUT_DATA32(p,v) do {memcpy(p,v,4);p+=4;} while(0)
#define ZB_ZCL_PACKET_PUT_DATA_N(p,v,n) do {memcpy(p,v,n);p+=n;} while(0)
static int atomic_get(int *p) {return *p;}
static int fast_windows;
static void extend_fast_poll(unsigned duration) {assert(duration==60000);fast_windows++;}
#define CONFIG_GLADE_INTERACTIVE_POLL_MS 60000
#define ZB_ZCL_CMD_CONFIG_REPORT 6
#define ZB_ZCL_CMD_WRITE_ATTRIB 2
    static int write_response_ok,write_response_failed;
    static int atomic_inc(int *p) {return (*p)++;}
static void zb_buf_free(uint8_t b) {(void)b;freed++;}
static int delayed(void (*cb)(uint8_t,uint16_t),uint16_t ep,int size) {
 (void)size;requests++;if(request_result)return request_result;
 assert(!pending);pending=cb;pending_ep=ep;return 0;
}
#define zb_buf_get_out_delayed_ext delayed
static int schedule(void (*cb)(uint8_t),uint8_t ep,int delay) {
 assert(delay==100);assert(!alarm);alarm=cb;alarm_ep=ep;return 0;
}
#define ZB_SCHEDULE_APP_ALARM schedule
static int cancel(void (*cb)(uint8_t),int ep) {(void)cb;(void)ep;alarm=0;return 0;}
#define ZB_SCHEDULE_APP_ALARM_CANCEL cancel
static int zb_zcl_finish_and_send_packet(uint8_t b,unsigned char *p,zb_addr_u *dst,
 int mode,int dst_ep,int ep,int profile,int cluster,void (*cb)(uint8_t)) {
 (void)b;(void)p;(void)mode;
 assert(dst->addr_short==0x1234 && dst_ep==1 && profile==260);
 if(send_result)return send_result;
 assert(cb && !confirmation);confirmation=cb;
 assert(packet[0]==0x18 && packet[2]==10);
 attributes[sends]=packet[3]|(packet[4]<<8);endpoints[sends]=ep;clusters[sends++]=cluster;return 0;
}
static void release_buffer(void) {assert(pending);void (*cb)(uint8_t,uint16_t)=pending;
 pending=0;cb(33,pending_ep);}
static void fire_alarm(void) {assert(alarm);void (*cb)(uint8_t)=alarm;alarm=0;cb(alarm_ep);}
static void complete_send(int status) {assert(confirmation);void (*cb)(uint8_t)=confirmation;
 confirmation=0;send_status.status=status;cb(33);}
""" + source[start:response_end] + r"""
int main(void) {
 zb_zcl_parsed_hdr_t h={.cluster_id=13};
 h.addr_data.common_data.source.addr_type=2;
 h.addr_data.common_data.source.u.short_addr=0x1234;
 h.addr_data.common_data.src_endpoint=1;
 h.addr_data.common_data.dst_endpoint=2;
 /* Ordinary state/health reads leave both replay and application polling untouched. */
 h.is_common_command=1;uint8_t state_read[]={0x55,0};
 assert(!metadata_request(&h,state_read,sizeof(state_read)));
 h.cluster_id=0;uint8_t health_read[]={0,0,7,0,0xfd,0xff};
 assert(!metadata_request(&h,health_read,sizeof(health_read)));
 assert(!requests && !sends && !fast_windows && !pending && !alarm);
 h.cluster_id=13;h.cmd_id=6;
 assert(metadata_request(&h,0,0) && requests==1 && fast_windows==1);
 h.cmd_id=0;
 bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);
 assert(requests==1 && sends==0 && metadata_targets[1].active);
 bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);assert(requests==1);
 for(unsigned i=0;i<7;i++) {
   release_buffer();assert(sends==(int)i+1 && !alarm && !pending);
   bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);assert(!alarm && !pending); /* No second send while APS is outstanding. */
   complete_send(0);fire_alarm();
 }
 unsigned expected[]={0x45,0x41,0x6a,0x55,0x75,0x1c,0x100};
 for(unsigned i=0;i<7;i++)assert(attributes[i]==expected[i] && endpoints[i]==2 && clusters[i]==13);
 assert(!metadata_busy && !alarm && !pending);
 freed=0;
 request_result=1;bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);fire_alarm();fire_alarm();fire_alarm();
 assert(!metadata_busy && !alarm);
 request_result=0;bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);send_result=1;
 release_buffer();fire_alarm();release_buffer();fire_alarm();release_buffer();fire_alarm();
 assert(!metadata_busy && !alarm && freed==3);
 send_result=0;bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);link_ready=0;release_buffer();
 assert(!metadata_busy && !alarm && freed==4);
 /* Asynchronous delivery failures also retry finitely and free each returned buffer. */
 link_ready=1;bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);
 for(int i=0;i<3;i++) {release_buffer();assert(!alarm);complete_send(205);fire_alarm();}
 assert(!metadata_busy && !confirmation && freed==7);
 /* Basic interview supplies every native entity's discovery attributes. */
 link_ready=1;h.cluster_id=0;sends=0;bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);
 bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER); /* Coalesce repeated reads while a field awaits a buffer. */
 while(metadata_busy) {if(pending)release_buffer();else if(confirmation)complete_send(0);else fire_alarm();}
 assert(sends==54 && !alarm && !pending);
 unsigned basic_ids[]={0x4000,6,1,3};
 for(unsigned j=0;j<4;j++) {
   int found=0;for(int i=0;i<sends;i++)if(endpoints[i]==1 && clusters[i]==0 && attributes[i]==basic_ids[j])found++;
   assert(found==1);
 }
 for(unsigned ep=1;ep<=3;ep++) {
   int found=0;for(int i=0;i<sends;i++)if(endpoints[i]==ep && clusters[i]==16 && attributes[i]==0x1c)found++;
   assert(found==1);
 }
 for(unsigned ep=1;ep<=6;ep++) {
   int found=0;for(int i=0;i<sends;i++)if(endpoints[i]==ep && clusters[i]==12 && attributes[i]==0x75)found++;
   assert(found==1);
 }
 /* A read during commissioning must wait, rather than vanish before join success. */
 h.cluster_id=13;h.addr_data.common_data.dst_endpoint=2;link_ready=0;
 bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);assert(!metadata_busy && metadata_targets[1].active && !pending && !alarm);
 link_ready=1;metadata_next(0);
 while(metadata_busy) {if(pending)release_buffer();else if(confirmation)complete_send(0);else fire_alarm();}
 /* A completed send from the old network cannot skip the new queue's first field. */
 bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);release_buffer();assert(confirmation && metadata_waiting);
 metadata_reset();bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);
 assert(metadata_busy && !pending && metadata_targets[1].field==0);
 complete_send(0);assert(metadata_targets[1].field==0);fire_alarm();
 release_buffer();assert(attributes[sends-1]==0x45);
 complete_send(0);fire_alarm();
 while(metadata_busy) {if(pending)release_buffer();else if(confirmation)complete_send(0);else fire_alarm();}
 /* Also fence a buffer allocation requested before reset but returned after it. */
 bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);assert(pending);int before=sends;
 metadata_reset();bootstrap_metadata(&h, h.cluster_id == 0 ? GL_METADATA_DISCOVERY : GL_METADATA_CLUSTER);release_buffer();assert(sends==before && !confirmation);
 fire_alarm();
 while(metadata_busy) {if(pending)release_buffer();else if(confirmation)complete_send(0);else fire_alarm();}
 /* A firmware-only read primes four Basic fields, not every endpoint. */
 h.cluster_id=0;uint8_t build_read[]={0,0x40};int firmware_sends=sends;
 assert(metadata_request(&h,build_read,sizeof(build_read)));
 while(metadata_busy) {if(pending)release_buffer();else if(confirmation)complete_send(0);else fire_alarm();}
 assert(sends==firmware_sends+4);
 for(int i=firmware_sends;i<sends;i++)assert(endpoints[i]==1 && clusters[i]==0);
 /* Write-response failure releases ownership and never schedules an action/report retry. */
 int response_freed=freed,response_requests=requests,response_sends=sends;
 send_status.status=1;write_response_sent(44);
 assert(freed==response_freed+1 && write_response_failed==1 && !write_response_ok);
 assert(requests==response_requests && sends==response_sends && !pending && !alarm && !confirmation);
 send_status.status=0;write_response_sent(45);
 assert(freed==response_freed+2 && write_response_ok==1 && write_response_failed==1);
 return 0;
}
"""
    cfile=tmp_path / "metadata.c"
    exe=tmp_path / "metadata.exe"
    cfile.write_text(harness)
    subprocess.run([str(ROOT / ".test-tools/ziglang/zig.exe"), "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I"+str(ROOT/'src/zigbee'), str(cfile), str(ROOT/'src/zigbee/native_protocol.c'), "-o", str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
