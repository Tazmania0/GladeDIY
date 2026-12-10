#ifndef GL_SETTINGS_STORE_H
#define GL_SETTINGS_STORE_H
#include "core.h"
/* Thread-context NVS operations. These do not enforce motor quiet time; the
 * controller owns that guard and serializes calls with state_lock. */
int gl_settings_load(struct gl_config *c, uint32_t *count, struct gl_can *can);
int gl_settings_save(const struct gl_config *c, uint32_t count, const struct gl_can *can);
/* True after a successful load with no current record, until the first save
 * succeeds. Corrupt/unreadable storage must not be reported as a fresh install. */
bool gl_settings_is_fresh(void);
#endif
