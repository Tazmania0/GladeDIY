"""Verify fresh-install network erasure and retention with the real settings backend."""
from pathlib import Path
import re
import subprocess

ROOT=Path(__file__).parents[1]


def test_fresh_install_erases_network_once_after_new_settings_exist(tmp_path):
    source=(ROOT/'src/zigbee/zigbee_device.c').read_text()
    helper=source[source.index('static void configure_network_storage('):source.index('void gl_zigbee_init(')]
    code=r'''
#include <assert.h>
#include <errno.h>
#include <string.h>
#include "app/settings_store.h"
#include <zephyr/settings/settings.h>
extern int (*gl_test_setting_set)(const char *,size_t,settings_read_cb,void *);
static bool present,erase_requested;
static int init_error,save_error;
static uint8_t saved[GL_RECORD_BYTES];
#define ZB_TRUE true
#define ZB_FALSE false
#define LOG_INF(...) ((void)0)
static void zigbee_erase_persistent_storage(bool erase) {erase_requested=erase;}
static int read_saved(void *arg,void *data,size_t len) {(void)arg;memcpy(data,saved,len);return len;}
int settings_subsys_init(void) {return init_error;}
int settings_load_subtree(const char *path) {
 assert(!strcmp(path,"glade")); /* The former namespace is never loaded. */
 return present ? gl_test_setting_set("interval-v1",sizeof(saved),read_saved,0) : 0;
}
int settings_save_one(const char *key,const void *data,size_t len) {
 assert(!strcmp(key,"glade/interval-v1") && len==sizeof(saved));
 if(save_error)return save_error;
 memcpy(saved,data,len);present=true;return 0;
}
''' + helper + r'''
int main(void) {
 struct gl_config c;struct gl_can can;uint32_t count;
 assert(!gl_settings_load(&c,&count,&can));
 assert(gl_settings_is_fresh() && c.enabled && c.interval_minutes==60 && !count && !can.tracking);
 configure_network_storage();assert(erase_requested);
 save_error=-EIO;assert(gl_settings_save(&c,0,&can)==-EIO && gl_settings_is_fresh());
 save_error=0;assert(!gl_settings_save(&c,1,&can) && !gl_settings_is_fresh());
 assert(saved[0]=='G' && saved[1]=='I');
 assert(!gl_settings_load(&c,&count,&can) && count==1 && !gl_settings_is_fresh());
 configure_network_storage();assert(!erase_requested);
 c.enabled=false;c.interval_minutes=36;assert(gl_can_reset(&can,10));can.used=17;
 assert(!gl_settings_save(&c,99,&can));
 assert(!gl_settings_load(&c,&count,&can));
 assert(!c.enabled && c.interval_minutes==36 && count==99 && can.used==17);
 configure_network_storage();assert(!erase_requested);
 /* Storage faults must not be misclassified as a new installation. */
 saved[0]^=1;assert(gl_settings_load(&c,&count,&can)==-EINVAL);
 configure_network_storage();assert(!erase_requested);
 init_error=-EIO;assert(gl_settings_load(&c,&count,&can)==-EIO);
 configure_network_storage();assert(!erase_requested);
 return 0;
}
'''
    cfile=tmp_path/'namespace.c';exe=tmp_path/'namespace.exe';cfile.write_text(code)
    subprocess.run([str(ROOT/'.test-tools/ziglang/zig.exe'),'cc','-std=c11','-Wall','-Wextra','-Werror',
                    '-I'+str(ROOT/'tests/stubs'),'-I'+str(ROOT/'src'),str(cfile),
                    str(ROOT/'src/app/core.c'),str(ROOT/'src/app/settings_store.c'),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)


def test_active_namespace_has_no_old_brand_or_prefix():
    paths=[p for folder in ['src','tests','scripts','integration/native'] for p in (ROOT/folder).rglob('*')
           if p.is_file() and '__pycache__' not in p.parts and p.suffix in ['.c','.h','.py','.ps1','.json','.md']]
    paths += [p for p in ROOT.iterdir() if p.is_file() and (p.suffix in ['.conf','.overlay','.yml','.yaml'] or p.name=='Kconfig')]
    # Construct the retired spelling so this audit doesn't itself retain an old identifier.
    forbidden=re.compile('air'+'wick'+r'|\b'+'a'+'w_'+r'|\b'+'A'+'W_',re.I)
    for path in paths:
        assert not forbidden.search(path.read_text(encoding='utf-8-sig')),str(path)
