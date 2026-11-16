#pragma once

#include "reflection/PhApi.hpp"

#include <concepts>
#include <cstdint>
#include <string>
#include <type_traits>

class PH_API PhRandom {
public:
  static float randFloat(float min = 0.f, float max = 1.f);
  static double randDouble(double min = 0.0, double max = 1.0);
  static int randInt(int min, int max);
  static uint32_t randUint32();
  static bool randBool();
  static std::string randId();

  // Sets the seed for the current thread's RNG engine.
  static void setSeed(uint32_t seed);

  // Returns a value in [0, 1) for the given floating-point type.
  template <std::floating_point T> static T rand01() {
    if constexpr (std::is_same_v<T, float>)
      return randFloat(T(0), T(1));
    else
      return randDouble(T(0), T(1));
  }
};
