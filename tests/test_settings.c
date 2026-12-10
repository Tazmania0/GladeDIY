#include "app/settings_store.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/settings/settings.h>
extern int (*gl_test_setting_set)(const char *, size_t, settings_read_cb, void *);
/* Minimal in-memory settings backend around the real production adapter. The
 * fail switch checks that unsuccessful writes do not clear fresh-install state. */
static unsigned checks;
static uint8_t saved[GL_RECORD_BYTES];
static bool present, fail;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(x)) {                                                                                \
            printf("FAIL line %u\n", __LINE__);                                                    \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)
static int read_saved(void *arg, void *data, size_t len) {
    (void)arg;
    memcpy(data, saved, len);
    return (int)len;
}
int settings_subsys_init(void) { return 0; }
int settings_load_subtree(const char *path) {
    if (strcmp(path, "glade"))
        return -EINVAL;
    /* Retired settings are ignored, without decoding or logging a load error. */
    int legacy = gl_test_setting_set("config", 172, read_saved, NULL);
    if (legacy != 0)
        return -EINVAL;
    return present ? gl_test_setting_set("interval-v1", sizeof(saved), read_saved, NULL) : 0;
}
int settings_save_one(const char *key, const void *data, size_t len) {
    if (strcmp(key, "glade/interval-v1") || len != sizeof(saved))
        return -EINVAL;
    if (fail)
        return -EIO;
    memcpy(saved, data, len);
    present = true;
    return 0;
}
int main(void) {
    struct gl_config c;
    struct gl_can can;
    uint32_t count;
    CHECK(!gl_settings_load(&c, &count, &can));
    CHECK(c.enabled && c.interval_minutes == 60 && count == 0 && !can.tracking);
    CHECK(gl_settings_is_fresh());
    fail = true;
    CHECK(gl_settings_save(&c, 0, &can) == -EIO);
    CHECK(gl_settings_is_fresh());
    fail = false;
    c.enabled = false;
    c.interval_minutes = 36;
    CHECK(gl_can_reset(&can, 123));
    can.used = 17;
    CHECK(!gl_settings_save(&c, 999, &can));
    CHECK(!gl_settings_is_fresh());
    c = (struct gl_config){0};
    memset(&can, 0, sizeof(can));
    count = 0;
    CHECK(!gl_settings_load(&c, &count, &can));
    CHECK(!c.enabled && c.interval_minutes == 36 && count == 999 && can.used == 17 &&
          can.reset_token == 123);
    CHECK(!gl_settings_is_fresh());
    fail = true;
    c.interval_minutes = 90;
    CHECK(gl_settings_save(&c, 1000, &can) == -EIO);
    CHECK(!gl_settings_load(&c, &count, &can));
    CHECK(c.interval_minutes == 36 && count == 999);
    saved[0] ^= 1;
    CHECK(gl_settings_load(&c, &count, &can) == -EINVAL);
    CHECK(!gl_settings_is_fresh()); /* Storage faults must not erase a paired network. */
    printf("PASS: %u settings-key/persistence checks\n", checks);
    return 0;
}
