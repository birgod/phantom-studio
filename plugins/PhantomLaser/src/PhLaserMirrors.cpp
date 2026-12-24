#include "PhLaserMirrors.hpp"

#include <algorithm>
#include <cmath>

std::vector<PhLaserPoint>
phLaserMirrored(const std::vector<PhLaserPoint> &points, int pointRate,
                float lag) {
  if (points.empty() || !(lag > 0.0f) || pointRate <= 0)
    return points;
  // Critically damped, which is 2 / w behind what goes on evenly. Exact for a
  // target that stays for the time of a point, however short the lag is.
  const float w = 2.0f / lag;
  const float t = 1.0f / static_cast<float>(pointRate);
  const float e = std::exp(-w * t);
  struct Axis {
    float at, speed = 0.0f;
    void follow(float to, float w, float t, float e) {
      const float off = at - to;
      const float push = speed + w * off;
      at = to + (off + push * t) * e;
      speed = (speed - w * push * t) * e;
    }
  };
  Axis x{points.front().x}, y{points.front().y};
  std::vector<PhLaserPoint> out(points.size());
  // Once more than it takes to swing in.
  const auto rounds =
      1 +
      std::min(20, static_cast<int>(std::ceil(
                       5.0f * lag / (t * static_cast<float>(points.size())))));
  for (int round = 0; round < rounds; ++round)
    for (size_t i = 0; i < points.size(); ++i) {
      x.follow(points[i].x, w, t, e);
      y.follow(points[i].y, w, t, e);
      out[i] = points[i];
      out[i].x = x.at;
      out[i].y = y.at;
    }
  return out;
}
