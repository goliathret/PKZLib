#pragma once
#include "../AnimationTypes.h"
#include <cmath>
#include <stdexcept>

namespace pkzlib::animation_detail
{
inline ANValue Normalize(ANValue q)
{
    float n = 0;
    for (float x : q)
        n += x * x;
    if (!std::isfinite(n) || n < 1e-12f)
        throw std::runtime_error("Animation contains an invalid quaternion.");
    for (float& x : q)
        x /= std::sqrt(n);
    return q;
}

inline ANValue Multiply(const ANValue& a, const ANValue& b)
{
    return {
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
} // namespace pkzlib::animation_detail
