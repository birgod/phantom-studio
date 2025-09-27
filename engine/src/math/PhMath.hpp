#pragma once

#include <algorithm>
#include <cmath>
#include <concepts>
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

// Converts degrees to radians.
template <std::floating_point T> inline constexpr T deg2rad(T degrees) {
  return degrees * PH_PI<T> / T(180.0);
}

// Converts radians to degrees.
template <std::floating_point T> inline constexpr T rad2deg(T radians) {
  return radians * T(180.0) / PH_PI<T>;
}

using std::lerp;

using std::clamp;

template <std::floating_point T>
inline bool isNearlyEqual(T a, T b, T tolerance = PH_EPSILON<T>) {
  return std::abs(a - b) <= tolerance;
}
