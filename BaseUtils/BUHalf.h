#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

inline float BUHalfToFloat(uint16_t value)
{
    const int exponent = (value >> 10) & 31;
    const float mantissa = float(value & 1023);
    const float sign = (value & 0x8000) ? -1.f : 1.f;
    if (exponent == 0)
        return sign * std::ldexp(mantissa, -24);
    if (exponent == 31)
        return mantissa ? std::numeric_limits<float>::quiet_NaN() : sign * std::numeric_limits<float>::infinity();
    return sign * std::ldexp(mantissa + 1024, exponent - 25);
}

// For values from 0 to 1
inline uint16_t BUUnitToHalf(float value)
{
    if (!(value > 0))
        return 0;
    int exponent = 0;
    const float mantissa = std::frexp(value, &exponent);
    if (exponent < -13)
        return uint16_t(std::lround(std::ldexp(value, 24)));
    return uint16_t(((exponent + 13) << 10) + std::lround(std::ldexp(mantissa, 11)));
}
