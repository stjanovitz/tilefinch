#ifndef TILEFINCH_RESOURCES_INTERNAL_H
#define TILEFINCH_RESOURCES_INTERNAL_H

/* Admission shared by stylesheet, image and font loaders. Each lane
   retains its own decode policy and reservation lifetime. */

#include <limits.h>
#include <stddef.h>

#include "tilefinch/platform.h"

static inline double resource_now_ms(void)
{
    return (double) tilefinch_platform_monotonic_time_us() * 0.001;
}

/* Zero means the stage expired; never pass it to the transport (where
   zero can select a default timeout). A positive fraction gets one tick. */
static inline long resource_timeout_ms(double deadline, double now, long cap)
{
    double left = deadline - now;
    if (!(left > 0.0) || cap <= 0) return 0;
    if (left >= (double) cap) return cap;
    return left < 1.0 ? 1 : (long) left;
}

/* Subtract settled charges before reservations, including when a limit
   has tightened since the last admission. */
static inline size_t resource_room(size_t limit, size_t charged, size_t reserved)
{
    if (charged >= limit || reserved >= limit - charged) return 0;
    return limit - charged - reserved;
}

#endif
