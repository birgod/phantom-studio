#include "math/PhHalf.hpp"

#include <cstring>

uint16_t phFloatToHalf(float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  const uint32_t sign = (bits >> 16) & 0x8000u;
  const uint32_t rawExponent = (bits >> 23) & 0xffu;
  uint32_t mantissa = bits & 0x7fffffu;
  if (rawExponent == 0xffu)
    return static_cast<uint16_t>(sign | (mantissa ? 0x7e00u : 0x7c00u));

  const int exponent = static_cast<int>(rawExponent) - 127 + 15;
  if (exponent >= 31)
    return static_cast<uint16_t>(sign | 0x7c00u);
  if (exponent <= 0) {
    if (exponent < -10)
      return static_cast<uint16_t>(sign);
    mantissa |= 0x800000u;
    const int shift = 14 - exponent;
    uint32_t half = mantissa >> shift;
    if ((mantissa >> (shift - 1)) & 1u)
      ++half;
    return static_cast<uint16_t>(sign | half);
  }
  // A carry out of the mantissa lands in the exponent, which is the next
  // value up -- so rounding needs no case of its own.
  uint32_t half = (static_cast<uint32_t>(exponent) << 10) | (mantissa >> 13);
  if (mantissa & 0x1000u)
    ++half;
  return static_cast<uint16_t>(sign | half);
}
