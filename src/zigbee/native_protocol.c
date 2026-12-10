#include "native_protocol.h"
#include <string.h>
/* Pure ZCL payload decoding, shared with host tests. Keep SDK buffers and
 * controller side effects outside this file so invalid writes cannot execute. */
enum gl_metadata_scope gl_native_metadata_scope(unsigned cluster, unsigned command,
                                                const uint8_t *data, size_t len) {
    bool native = cluster == 12 || cluster == 13 || cluster == 15 || cluster == 16;
    /* Standard Analog Input/Output and Binary Input/Output clusters. Only
     * capability/identity reads need extra metadata; normal values do not. */
    if (command == 0x06) /* Configure Reporting is a configuration trigger. */
        return native ? GL_METADATA_CLUSTER : GL_METADATA_NONE;
    if (command != 0x00 || !data || !len || (len & 1))
        return GL_METADATA_NONE;
    enum gl_metadata_scope scope = GL_METADATA_NONE;
    for (size_t i = 0; i < len; i += 2) {
        unsigned attr = data[i] | ((unsigned)data[i + 1] << 8);
        if (cluster == 0) {
            /* Only identity interview primes all endpoints. Version-only
               availability probes must not cause a 52-report replay. */
            if (attr == 4 || attr == 5)
                return GL_METADATA_DISCOVERY;
            if (attr == 1 || attr == 3 || attr == 6 || attr == 0x4000)
                scope = GL_METADATA_CLUSTER;
        } else if (native && (attr == 0x1c || (cluster == 13 && attr == 0x100) ||
                   ((cluster == 12 || cluster == 13) &&
                    (attr == 0x41 || attr == 0x45 || attr == 0x6a || attr == 0x75)))) {
            scope = GL_METADATA_CLUSTER;
        }
    }
    /* present_value/status-only reads use the SDK's normal response. */
    return scope;
}
bool gl_action_seen(const struct gl_action_history *h, uint16_t source, uint8_t seq, int64_t now) {
    /* Sequence numbers alone are not unique across devices. Include the sender
     * and a finite lifetime so retransmissions coalesce but later reuse works. */
    for (unsigned i = 0; i < 8; i++)
        if (h->entries[i].until > now && h->entries[i].source == source && h->entries[i].seq == seq)
            return true;
    return false;
}
void gl_action_remember(struct gl_action_history *h, uint16_t source, uint8_t seq, int64_t now) {
    /* Small bounded ring: no allocation or persistent writes for RF retries. */
    unsigned i = h->cursor++ % 8;
    h->entries[i].source = source;
    h->entries[i].seq = seq;
    h->entries[i].until = now + 180000;
}
uint8_t gl_native_write(unsigned ep, unsigned cluster, const uint8_t *data, size_t len,
                        struct gl_native_op *out) {
    /* Return a ZCL status, not errno. Accept exactly one present_value record;
     * extra/truncated bytes must not cause a partial multi-record update. */
    if (len < 3)
        return 0x80;
    unsigned attr = data[0] | (data[1] << 8), type = data[2];
    if (cluster == 13 && (ep == 1 || ep == 2)) {
        if (attr != 0x55)
            return 0x88;
        if (type != 0x39)
            return 0x8d;
        if (len != 7)
            return 0x80;
        uint32_t bits = data[3] | ((uint32_t)data[4] << 8) | ((uint32_t)data[5] << 16) |
                        ((uint32_t)data[6] << 24);
        float f;
        /* Decode without unaligned float loads or pointer-aliasing violations.
         * Reject NaN/Inf before conversion, then require an exact integer. */
        memcpy(&f, &bits, 4);
        if ((bits & 0x7f800000u) == 0x7f800000u || f < 1 || f > (ep == 1 ? 1440 : 100000))
            return 0x87;
        uint32_t n = (uint32_t)f;
        if ((float)n != f)
            return 0x87;
        *out = (struct gl_native_op){ep == 1 ? GL_NATIVE_INTERVAL : GL_NATIVE_CAPACITY, n};
        return 0;
    }
    if (cluster == 16 && ep >= 1 && ep <= 3) {
        /* Binary Output endpoints: automatic, momentary manual spray, and
         * cancellable new-can arm. They all carry strict ZCL booleans 0/1. */
        if (attr != 0x55)
            return 0x88;
        if (type != 0x10)
            return 0x8d;
        if (len != 4)
            return 0x80;
        if (data[3] > 1)
            return 0x87;
        *out = (struct gl_native_op){ep == 1 ? GL_NATIVE_ENABLE
                                                  : (ep == 2 ? GL_NATIVE_MANUAL : GL_NATIVE_RESET),
                                     data[3]};
        return 0;
    }
    return 0x86;
}
