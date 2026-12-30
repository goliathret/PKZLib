#pragma once
#include "../AnimationTypes.h"
#include <algorithm>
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

inline ANValue Interpolate(const ANValue& a, ANValue b, float t, bool rotation)
{
    float left = 1 - t, right = t;
    if (rotation)
    {
        float dot = 0;
        for (int i = 0; i < 4; ++i)
            dot += a[i] * b[i];
        if (dot < 0)
        {
            for (float& x : b)
                x = -x;
            dot = -dot;
        }
        if (dot < .9995f)
        {
            const float angle = std::acos(std::min(dot, 1.f));
            left = std::sin((1 - t) * angle) / std::sin(angle);
            right = std::sin(t * angle) / std::sin(angle);
        }
    }
    ANValue value{};
    for (int i = 0; i < 4; ++i)
        value[i] = left * a[i] + right * b[i];
    return rotation ? Normalize(value) : value;
}
} // namespace pkzlib::animation_detail
