#pragma once

#include <algorithm>
#include <cmath>
#include <concepts>
#include <limits>
#include <numbers>

template <std::floating_point T> constexpr T PH_PI = std::numbers::pi_v<T>;

template <std::floating_point T>
constexpr T PH_TAU = std::numbers::pi_v<T> * T(2.0);

template <std::floating_point T>
constexpr T PH_HALF_PI = std::numbers::pi_v<T> / T(2.0);

template <std::floating_point T>
constexpr T PH_QUARTER_PI = std::numbers::pi_v<T> / T(4.0);

template <std::floating_point T>
constexpr T PH_EPSILON = std::numeric_limits<T>::epsilon() * T(100.0);

constexpr float PH_PI_F = PH_PI<float>;
constexpr float PH_TAU_F = PH_TAU<float>;
constexpr float PH_HALF_PI_F = PH_HALF_PI<float>;
constexpr float PH_QUARTER_PI_F = PH_QUARTER_PI<float>;
constexpr float PH_EPSILON_F = PH_EPSILON<float>;

constexpr double PH_PI_D = PH_PI<double>;
constexpr double PH_TAU_D = PH_TAU<double>;
constexpr double PH_HALF_PI_D = PH_HALF_PI<double>;
constexpr double PH_QUARTER_PI_D = PH_QUARTER_PI<double>;
constexpr double PH_EPSILON_D = PH_EPSILON<double>;

template <std::floating_point T> inline constexpr T deg2rad(T degrees) {
  return degrees * PH_PI<T> / T(180.0);
}

template <std::floating_point T> inline constexpr T rad2deg(T radians) {
  return radians * T(180.0) / PH_PI<T>;
}

// Fuzzy comparisons

template <std::floating_point T>
inline constexpr bool fuzzyZero(T a, T eps = PH_EPSILON<T>) {
  return std::abs(a) <= eps;
}

template <std::floating_point T>
inline constexpr bool fuzzyEqual(T a, T b, T eps = PH_EPSILON<T>) {
  return std::abs(a - b) <= eps;
}

template <std::floating_point T>
inline constexpr bool fuzzyLess(T a, T b, T eps = PH_EPSILON<T>) {
  return (b - a) > eps;
}

template <std::floating_point T>
inline constexpr bool fuzzyLessOrEqual(T a, T b, T eps = PH_EPSILON<T>) {
  return (a - b) <= eps;
}

template <std::floating_point T>
inline constexpr bool fuzzyGreater(T a, T b, T eps = PH_EPSILON<T>) {
  return (a - b) > eps;
}

template <std::floating_point T>
inline constexpr bool fuzzyGreaterOrEqual(T a, T b, T eps = PH_EPSILON<T>) {
  return (b - a) <= eps;
}

// Returns -1, 0, or 1
template <std::floating_point T>
inline constexpr int fuzzyCompare(T a, T b, T eps = PH_EPSILON<T>) {
  if (fuzzyEqual(a, b, eps))
    return 0;
  return a < b ? -1 : 1;
}

template <std::totally_ordered T> inline constexpr int compare(T a, T b) {
  if (a < b)
    return -1;
  if (a > b)
    return 1;
  return 0;
}
