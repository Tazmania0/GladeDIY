#ifndef GL_MAC_DIAGNOSTICS_H
#define GL_MAC_DIAGNOSTICS_H
#include <stdbool.h>
#include <stdint.h>
bool gl_mac_is_data_request(const uint8_t *frame);
/* Volatile observations only; unavailable until built with MAC diagnostics.
 * poll_ack_age_ms is meaningful only once poll_ack_seen becomes true. */
struct gl_mac_stats {
    uint32_t tx, polls, rejected, done, ack, pending, failed, last_error;
    uint32_t poll_done, poll_failed, poll_gap_max_ms, poll_ack_age_ms;
    uint32_t poll_failure_streak, poll_failure_max;
    bool poll_ack_seen;
};
void gl_mac_stats_snapshot(struct gl_mac_stats *out);
#endif
