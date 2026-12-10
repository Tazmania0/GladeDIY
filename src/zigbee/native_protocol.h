#ifndef GL_NATIVE_PROTOCOL_H
#define GL_NATIVE_PROTOCOL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* A validated intent only. The Zigbee adapter routes it to controller APIs;
 * decoding never starts a motor, changes counters or saves settings. */
enum gl_native_kind {
    GL_NATIVE_ENABLE,
    GL_NATIVE_INTERVAL,
    GL_NATIVE_CAPACITY,
    GL_NATIVE_MANUAL,
    GL_NATIVE_RESET
};
struct gl_native_op {
    enum gl_native_kind kind;
    uint32_t value;
};
enum gl_metadata_scope {
    GL_METADATA_NONE,
    GL_METADATA_CLUSTER,
    GL_METADATA_DISCOVERY
};
/* Payload is the unmodified ZCL command body, without its frame header. */
enum gl_metadata_scope gl_native_metadata_scope(unsigned cluster, unsigned command,
                                                const uint8_t *data, size_t len);
struct gl_action_history {
    /* Volatile replay window; pairing resets it because peer/sequence context
     * belongs to the old network. Use separate instances for unrelated actions. */
    struct {
        uint16_t source;
        uint8_t seq;
        int64_t until;
    } entries[8];
    unsigned cursor;
};
bool gl_action_seen(const struct gl_action_history *history, uint16_t source, uint8_t seq,
                    int64_t now);
void gl_action_remember(struct gl_action_history *history, uint16_t source, uint8_t seq,
                        int64_t now);
/* Zero means success and initializes out; errors are standard ZCL status bytes. */
uint8_t gl_native_write(unsigned ep, unsigned cluster, const uint8_t *data, size_t len,
                        struct gl_native_op *out);
#endif
