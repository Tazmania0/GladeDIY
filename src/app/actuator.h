#ifndef GL_ACTUATOR_H
#define GL_ACTUATOR_H
#include <stdbool.h>
#include <stdint.h>

/* One result per accepted operation. status == 0 means the electrical sequence
 * completed; it does not confirm that the mechanism moved or aerosol emerged.
 * finished_ms is real boot-relative time, suitable for counters/flash holdoff. */
struct gl_actuator_result { int status; bool positioning; int64_t finished_ms; };
/* Called once after board setup. notify only wakes the controller and must be
 * ISR-safe: phase/timeout completion normally happens in the RTC interrupt. */
int gl_actuator_init(void (*notify)(void));
/* Thread context only: the MX1508 voltage check can block on ADC conversion.
 * positioning selects boot reverse instead of a spray. No commands are queued;
 * a running operation or an uncollected result returns -EBUSY. */
int gl_actuator_start(bool positioning);
/* Includes completed-but-uncollected results, so accounting is never overtaken
 * by the next operation and application flash stays guarded until collection. */
bool gl_actuator_busy(void);
/* Copy and consume a completion exactly once. A positioning result never
 * represents a spray; callers must also check status before incrementing use. */
bool gl_actuator_collect(struct gl_actuator_result *result);
/* Force outputs off; an interrupted operation becomes an -ECANCELED result.
 * Unlike the HA momentary switch's OFF, this is an actual actuator abort. */
void gl_actuator_stop(void);
#endif
