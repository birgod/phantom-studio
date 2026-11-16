#include "device/ptz/PhPtzCamera.hpp"

#include <cmath>
#include <numbers>

PhQuaternionf phPtzRotation(double pan, double tilt) {
  constexpr double kRadian = std::numbers::pi / 180.0;
  // A positive turn about +y takes +z to the right, as a pan does; one about
  // +x takes +z down, the opposite of a tilt.
  return PhQuaternionf::fromEulerYXZ(
      PhVector3f(static_cast<float>(-tilt * kRadian),
                 static_cast<float>(pan * kRadian), 0.0f));
}

int phPtzSpeedStep(double degreesPerSecond, const double *table, int count,
                   int first) {
  const double wanted = std::abs(degreesPerSecond);
  if (wanted <= 0.0 || count <= 0)
    return 0;
  int best = 0;
  for (int i = 1; i < count; ++i)
    if (std::abs(table[i] - wanted) < std::abs(table[best] - wanted))
      best = i;
  return first + best;
}
