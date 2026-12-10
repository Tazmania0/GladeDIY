#include "settings_store.h"
#include <zephyr/settings/settings.h>
#include <errno.h>
#include <string.h>
/* Storage adapter only: record format/CRC live in core.c; flash timing and
 * retry/dirty-state policy live in controller.c. No motor/stack calls here. */
static uint8_t record[GL_RECORD_BYTES];
static bool found;
static bool fresh;
static int load_error;
static size_t record_len;
static int setting_set(const char *name, size_t len, settings_read_cb read_cb, void *arg) {
    /* The settings framework enumerates keys before load() can validate the
     * full record. Latch read errors so a bad key is not treated as absent. */
    if (strcmp(name, "interval-v1"))
        return 0; /* Intentionally ignore retired and unrelated application keys. */
    found = true;
    if (len != GL_RECORD_BYTES) {
        load_error = -EINVAL;
        return 0;
    }
    record_len = len;
    int got = read_cb(arg, record, len);
    if (got < 0 || (size_t)got != len)
        load_error = got < 0 ? got : -EIO;
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(glade, "glade", NULL, setting_set, NULL, NULL);
int gl_settings_load(struct gl_config *c, uint32_t *count, struct gl_can *can) {
    /* A missing record is a valid fresh install; a malformed existing record
     * is an error, not permission to silently overwrite old counters. */
    gl_config_default(c);
    gl_can_default(can);
    *count = 0;
    found = false;
    fresh = false;
    load_error = 0;
    int rc = settings_subsys_init();
    if (rc)
        return rc;
    rc = settings_load_subtree("glade");
    if (rc)
        return rc;
    if (load_error)
        return load_error;
    if (found && !gl_record_decode(c, count, can, record, record_len))
        return -EINVAL;
    fresh = !found;
    return 0;
}
bool gl_settings_is_fresh(void) {
    return fresh;
}
int gl_settings_save(const struct gl_config *c, uint32_t count, const struct gl_can *can) {
    /* One combined record keeps interval/counters/registration consistent.
     * The caller must already have excluded motor activity and its quiet window. */
    uint8_t candidate[GL_RECORD_BYTES];
    if (!gl_config_valid(c) || !gl_can_valid(can))
        return -EINVAL;
    gl_record_encode(c, count, can, candidate);
    int rc = settings_save_one("glade/interval-v1", candidate, sizeof(candidate));
    /* Only successful persistence clears fresh-install status, which Zigbee
     * also uses when deciding whether old network credentials may be erased. */
    if (!rc)
        fresh = false;
    return rc;
}
