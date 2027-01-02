// SPDX-License-Identifier: MPL-2.0
// These four callbacks use SuppressGCTransition, so their targets must be native.
// The host supplies four rows of floats: position, quaternion, scale and tint.
#include <stdint.h>

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

EXPORT int set_vector(int64_t context, int64_t entity, int property, float x, float y, float z, float w)
{
    if (entity != 1 || property < 0 || property > 3) return 1;
    float *p = (float *)(intptr_t)context + property * 4;
    p[0] = x;
    p[1] = y;
    p[2] = z;
    p[3] = w;
    return 0;
}

EXPORT int get_vector(int64_t context, int64_t entity, int property, float *out)
{
    if (entity != 1 || property < 0 || property > 3) return 1;
    const float *p = (const float *)(intptr_t)context + property * 4;
    for (int i = 0; i < 4; ++i) out[i] = p[i];
    return 0;
}

EXPORT int set_position(int64_t context, int64_t entity, float x, float y, float z)
{
    return set_vector(context, entity, 0, x, y, z, 0);
}

EXPORT int get_position(int64_t context, int64_t entity, float *x, float *y, float *z)
{
    float p[4];
    if (get_vector(context, entity, 0, p)) return 1;
    *x = p[0];
    *y = p[1];
    *z = p[2];
    return 0;
}
