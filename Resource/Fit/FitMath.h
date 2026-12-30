#pragma once
#include "../../BaseUtils/BUMatrix.h"
#include <cmath>

namespace pkzlib::fit
{
constexpr float kPi = 3.14159265f;

inline BUVector3 Unit(const BUVector3& v, const BUVector3& other = {0, 1, 0})
{
    const float length = v.Length();
    return length > 1e-12f && std::isfinite(length) ? v / length : other;
}

inline BUMatrix Stretch(const BUVector3& axis, float along, float across)
{
    BUMatrix out;
    const float d[] = {axis.x, axis.y, axis.z};
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            out.m[c][r] = (along - across) * d[c] * d[r] + (c == r ? across : 0);
    return out;
}
} // namespace pkzlib::fit
