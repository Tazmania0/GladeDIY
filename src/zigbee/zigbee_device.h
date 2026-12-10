#ifndef GL_ZIGBEE_DEVICE_H
#define GL_ZIGBEE_DEVICE_H
#include <stdbool.h>
/* Initialize once after the controller. Other entry points are controller-thread
 * bridges into stack-owned callbacks; they do not directly perform radio I/O. */
void gl_zigbee_init(void);
void gl_zigbee_publish(void);
void gl_zigbee_interaction(void);
void gl_zigbee_pair(void);
/* Stack scheduler liveness, independent of whether a parent is reachable. */
bool gl_zigbee_healthy(void);
void gl_zigbee_diagnostics(void);
#endif
