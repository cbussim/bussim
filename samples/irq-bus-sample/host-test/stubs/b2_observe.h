/* Host-test stand-in for b2_observe.h (part of the bench
 * project, not in this repository). The B2 blink helper only
 * drives a monitor LED on the real board; the harness makes it
 * a no-op. */
#ifndef HOSTTEST_B2_OBSERVE_H
#define HOSTTEST_B2_OBSERVE_H

#include <stdint.h>

void b2_start_blink(uint32_t a, uint32_t b, uint32_t c);

#endif
