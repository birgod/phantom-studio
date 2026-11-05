#pragma once

#include <cmath>
#include <numbers>

// A One Euro filter (Casiez et al.): little smoothing when a value moves fast,
// much when it is still, so it is steady without lagging a quick move.
//   minCutoff  hertz. Lower is steadier when still, and slower to catch up.
//   beta       how much the cutoff rises with speed. Higher lags less.
struct PhOneEuroFilter {
  bool primed = false;
  float value = 0.0f;
  float rate = 0.0f;

  float operator()(float x, float dt, float minCutoff, float beta,
                   float rateCutoff = 1.0f) {
    if (!primed || dt <= 0.0f) {
      primed = true;
      value = x;
      rate = 0.0f;
      return x;
    }
    const auto alpha = [dt](float cutoff) {
      const float tau = 1.0f / (2.0f * std::numbers::pi_v<float> * cutoff);
      return 1.0f / (1.0f + tau / dt);
    };
    const float raw = (x - value) / dt;
    rate += alpha(rateCutoff) * (raw - rate);
    value += alpha(minCutoff + beta * std::abs(rate)) * (x - value);
    return value;
  }
};
