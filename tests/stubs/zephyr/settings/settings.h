#ifndef TEST_SETTINGS_H
#define TEST_SETTINGS_H
#include <stddef.h>
typedef int (*settings_read_cb)(void *, void *, size_t);
/* Expose the registered callback to the host test instead of creating Zephyr
 * linker sections. Only the narrow settings API used by production is stubbed. */
#define SETTINGS_STATIC_HANDLER_DEFINE(name,path,get,set,commit,exporter) \
    int (*gl_test_setting_set)(const char *,size_t,settings_read_cb,void *)=set
int settings_subsys_init(void);
int settings_load_subtree(const char *path);
int settings_save_one(const char *key,const void *data,size_t len);
#endif
