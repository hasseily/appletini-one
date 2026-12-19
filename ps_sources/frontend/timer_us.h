#ifndef APPLETINI_TIMER_US_H
#define APPLETINI_TIMER_US_H

#include <stdint.h>
#include "xiltimer.h"

/* The BSP can expand COUNTS_PER_SECOND to cpu_hz / 2. Split the
 * timestamp before multiplying so long uptimes keep their full range. */
static inline uint64_t timer_ticks_us(uint64_t ticks)
{
    const uint64_t hz = (uint64_t)(COUNTS_PER_SECOND);
    return (ticks / hz) * 1000000ULL + (ticks % hz) * 1000000ULL / hz;
}

#endif
