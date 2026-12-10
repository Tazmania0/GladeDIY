#include "mac_diagnostics.h"
#include <zboss_api.h>
#include <zb_macll.h>
#include <zb_transceiver.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/kernel.h>
/* Debug-only linker wrappers: observe SDK TX/completion calls and forward the
 * original arguments/return values unchanged. Never add retries or RF policy.
 * Atomics keep ISR-updated counters readable by the diagnostic thread. */
static atomic_t tx, polls, rejected, done, ack, pending, failed, last_error;
static atomic_t inflight_poll, poll_done, poll_failed, poll_last_ms, poll_seen;
static atomic_t poll_gap_max_ms, poll_ack_ms, poll_ack_seen;
static atomic_t poll_failure_streak, poll_failure_max;
zb_bool_t __real_zb_trans_transmit(zb_uint8_t wait_type, zb_time_t at,
                                  zb_uint8_t *frame, zb_uint8_t channel);
void __real_zb_macll_transmitted_raw(zb_uint8_t *frame);
void __real_zb_macll_transmit_failed(zb_uint8_t error);
zb_bool_t __wrap_zb_trans_transmit(zb_uint8_t wait_type, zb_time_t at,
                                  zb_uint8_t *frame, zb_uint8_t channel) {
    atomic_inc(&tx);
    bool is_poll = gl_mac_is_data_request(frame);
    atomic_val_t previous_poll = atomic_set(&inflight_poll, is_poll);
    if (is_poll) {
        atomic_inc(&polls);
        uint32_t now = k_uptime_get_32();
        if (atomic_get(&poll_seen)) {
            uint32_t gap = now - (uint32_t)atomic_get(&poll_last_ms);
            if (gap > (uint32_t)atomic_get(&poll_gap_max_ms))
                atomic_set(&poll_gap_max_ms, gap);
        }
        atomic_set(&poll_last_ms, now);
        atomic_set(&poll_seen, 1);
    }
    zb_bool_t result = __real_zb_trans_transmit(wait_type, at, frame, channel);
    if (!result) {
        /* An immediately rejected submission did not replace the previously
         * accepted transaction whose completion may still arrive. */
        atomic_inc(&rejected);
        atomic_set(&inflight_poll, previous_poll);
    }
    return result;
}
void __wrap_zb_macll_transmitted_raw(zb_uint8_t *frame) {
    /* A non-null completion frame carries an ACK; its frame-pending bit tells
     * whether the parent has buffered traffic for this sleepy end device. */
    atomic_inc(&done);
    if (atomic_set(&inflight_poll, 0)) {
        atomic_inc(&poll_done);
        if (frame) {
            atomic_set(&poll_ack_ms, k_uptime_get_32());
            atomic_set(&poll_ack_seen, 1);
            atomic_clear(&poll_failure_streak);
        }
    }
    if (frame) {
        atomic_inc(&ack);
        if (frame[0] >= 3 && (frame[1] & 0x10))
            atomic_inc(&pending);
    }
    __real_zb_macll_transmitted_raw(frame);
}
void __wrap_zb_macll_transmit_failed(zb_uint8_t error) {
    atomic_inc(&failed);
    atomic_set(&last_error, error);
    if (atomic_set(&inflight_poll, 0)) {
        atomic_inc(&poll_failed);
        uint32_t streak = atomic_inc(&poll_failure_streak) + 1;
        if (streak > (uint32_t)atomic_get(&poll_failure_max))
            atomic_set(&poll_failure_max, streak);
    }
    __real_zb_macll_transmit_failed(error);
}
void gl_mac_stats_snapshot(struct gl_mac_stats *out) {
    /* Individual counters are atomic, but this is an approximate observation,
     * not a transactionally frozen set. No radio/stack lock is taken here. */
    *out = (struct gl_mac_stats){atomic_get(&tx), atomic_get(&polls),
        atomic_get(&rejected), atomic_get(&done), atomic_get(&ack),
        atomic_get(&pending), atomic_get(&failed), atomic_get(&last_error),
        atomic_get(&poll_done), atomic_get(&poll_failed), atomic_get(&poll_gap_max_ms),
        k_uptime_get_32() - (uint32_t)atomic_get(&poll_ack_ms),
        atomic_get(&poll_failure_streak), atomic_get(&poll_failure_max),
        atomic_get(&poll_ack_seen) != 0};
}
