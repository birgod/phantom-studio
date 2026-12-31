#include "render/PhGradientBlock2d.hpp"

#include <algorithm>

void PhGradientBlock2d::setPaint(const PhVectorPaint &paint) {
  how[0] = paint.kind == PhVectorPaint::Kind::Radial    ? 1
           : paint.kind == PhVectorPaint::Kind::Angular ? 2
                                                        : 0;
  const PhVector2f middle = paint.focalWithin();
  focal[0] = middle.x();
  focal[1] = middle.y();
  focal[2] = paint.focalRadiusWithin();
  how[1] = static_cast<int32_t>(paint.spread);
  moved[0] = paint.offsetWithin();
  const auto put = [&](int i, float place, const PhColor &color) {
    at[i] = place;
    const float rgba[] = {color.r, color.g, color.b, color.a};
    std::ranges::copy(rgba, colors[i]);
  };
  const int count = static_cast<int>(
      std::min(paint.stops.size(), static_cast<size_t>(kMostStops) + 1));
  how[2] = std::min(count, kMostStops);
  for (int i = 0; i < how[2]; ++i) {
    if (count > kMostStops) { // too many: what they come to, evenly apart
      const float place = static_cast<float>(i) / (kMostStops - 1);
      put(i, place, paint.colorAlong(place));
    } else {
      const auto &stop = paint.stops[static_cast<size_t>(i)];
      put(i, stop.at, stop.color);
    }
  }
}

void PhGradientBlock2d::setPlaces(const PhVectorTransform &m) {
  const float x[] = {m[0], m[2], m[4]}, y[] = {m[1], m[3], m[5]};
  std::ranges::copy(x, rowX);
  std::ranges::copy(y, rowY);
}
