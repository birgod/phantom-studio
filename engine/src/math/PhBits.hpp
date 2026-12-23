#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// The bits of whole numbers, for what has its numbers as double or float: the
// Math node, the expressions and the signals, which all give the same.
//
// What is after the point is left off first: 2.9 is 2, and -2.9 is -2. Below
// zero they are as in any whole number of a computer, so that phBitNot(0) is
// -1, and x & 255 of -1 is 255. What is no number is 0.
//
// ⚠️ A double has 53 bits and a float 24: of a signal above 16777216 the lowest
// are lost before they get here.

inline int64_t phWhole(double x) {
  // Turning one that does not fit into an int64_t is undefined.
  constexpr double kMost = 9007199254740991.0; // 2^53 - 1
  return std::isnan(x) ? 0
                       : static_cast<int64_t>(std::clamp(x, -kMost - 1, kMost));
}

inline double phBitAnd(double a, double b) {
  return static_cast<double>(phWhole(a) & phWhole(b));
}
inline double phBitOr(double a, double b) {
  return static_cast<double>(phWhole(a) | phWhole(b));
}
inline double phBitXor(double a, double b) {
  return static_cast<double>(phWhole(a) ^ phWhole(b));
}
inline double phBitNot(double a) { return static_cast<double>(~phWhole(a)); }

// Up by so many places, each of which doubles it, and down when `places` is
// below zero. What goes out below is gone; nothing goes out above, where it
// ends at the largest there is.
inline double phBitShift(double a, double places) {
  const auto by =
      static_cast<int>(std::clamp<int64_t>(phWhole(places), -64, 64));
  const double moved = std::ldexp(static_cast<double>(phWhole(a)), by);
  return static_cast<double>(phWhole(std::floor(moved)));
}
