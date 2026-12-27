#include "animation/PhBlendSpace.hpp"

#include <algorithm>

// Gradient band interpolation (Johansen, "Automated Semi-Procedural Animation
// for Character Locomotion", 6.3): each point's say falls off towards every
// other, and the least of that counts. It wants no triangles, so the points may
// lie on a line, or anywhere.
std::vector<double> phBlendWeights(std::span<const PhVector2f> points,
                                   const PhVector2f &at) {
  std::vector<double> weights(points.size(), 1.0);
  double total = 0.0;
  for (size_t i = 0; i < points.size(); ++i) {
    const PhVector2f here = at - points[i];
    for (const PhVector2f &other : points) {
      const PhVector2f way = other - points[i];
      const double length = way.dot(way);
      // Two in one place share it.
      if (length > 1e-12)
        weights[i] = std::min(
            weights[i], std::clamp(1.0 - here.dot(way) / length, 0.0, 1.0));
    }
    total += weights[i];
  }
  for (double &weight : weights)
    weight =
        total > 0.0 ? weight / total : 1.0 / static_cast<double>(points.size());
  return weights;
}
