#include "core/PhGradient.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <utility>

PhGradient::PhGradient(std::vector<PhGradientStop> stops) {
  setStops(std::move(stops));
}

void PhGradient::setStops(std::vector<PhGradientStop> stops) {
  _stops = std::move(stops);
  for (PhGradientStop &stop : _stops)
    stop.position = std::clamp(stop.position, 0.0f, 1.0f);
  // Stable: two at one place are a hard edge, the later one after it.
  std::ranges::stable_sort(_stops, {}, &PhGradientStop::position);
}

PhColor PhGradient::color(float position) const {
  if (_stops.empty())
    return PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  const auto next =
      std::ranges::upper_bound(_stops, position, {}, &PhGradientStop::position);
  if (next == _stops.begin())
    return _stops.front().color;
  if (next == _stops.end())
    return _stops.back().color;
  const PhGradientStop &from = *std::prev(next);
  return from.color.lerp(next->color, (position - from.position) /
                                          (next->position - from.position));
}

PH_REGISTRATION {
  PhType<PhGradientStop>("GradientStop")
      .module("Core")
      .constructor<>()
      .property("position", &PhGradientStop::position)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description, "Where along the gradient, from 0 to 1.")
      .property("color", &PhGradientStop::color)
      .meta(PhMeta::Description, "The colour there.");
}

PH_REGISTRATION {
  PhType<PhGradient>("Gradient")
      .module("Core")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "Colours along a line, blended from each stop to the next.")
      .property("stops", &PhGradient::stops, &PhGradient::setStops)
      .meta(PhMeta::Description, "The colours and where they are.");
}
