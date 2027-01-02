// SPDX-License-Identifier: MPL-2.0
// Native targets for SuppressGCTransition. The host owns all position slots.
#include <stdint.h>
#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

EXPORT int set_position(int64_t context, int64_t entity, float x, float y, float z)
{
    if (entity <= 0 || entity >= 32) return 1;
    ((float *)(intptr_t)context)[entity] = x;
    return 0;
}

EXPORT int get_position(int64_t context, int64_t entity, float *x, float *y, float *z)
{
    if (entity <= 0 || entity >= 32) return 1;
    *x = ((const float *)(intptr_t)context)[entity];
    *y = *z = 0;
    return 0;
}
