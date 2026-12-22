/* rt_native.h: rt_pc.h's buffers for the port's own C++ sources, which use
 * the ordinary C library. */
#ifndef RT_NATIVE_H
#define RT_NATIVE_H
#include "psxpc.h"
#define RT_LOW_RAM_BASE 0x80010000u
#define RT_LOW_RAM_SIZE (0x800EFA20u - RT_LOW_RAM_BASE)
#endif
