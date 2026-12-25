#include "core/PhGradient.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace {

using Members = std::map<std::string, PhVariant>;
using List = std::vector<PhVariant>;

constexpr std::array kChannels{"r", "g", "b", "a"};

std::optional<float> numberOf(const PhVariant &value) {
  if (!value.isNumeric() || !std::isfinite(value.toDouble()))
    return std::nullopt;
  return static_cast<float>(value.toDouble());
}

std::optional<PhColor> colorOf(const PhVariant &value) {
  if (const auto color = value.getAs<PhColor>())
    return *color;
  std::array<float, 4> numbers{0.0f, 0.0f, 0.0f, 1.0f};
  const auto members = value.getAs<Members>();
  const auto list = members ? nullptr : value.getAs<List>();
  if (!members && (!list || list->size() < 3))
    return std::nullopt;
  for (size_t i = 0; i < numbers.size(); ++i) {
    const PhVariant *given = nullptr;
    if (list)
      given = i < list->size() ? &(*list)[i] : nullptr;
    else if (const auto at = members->find(kChannels[i]); at != members->end())
      given = &at->second;
    if (!given)
      continue;
    const auto number = numberOf(*given);
    if (!number)
      return std::nullopt;
    numbers[i] = *number;
  }
  return PhColor(numbers[0], numbers[1], numbers[2], numbers[3]);
}

} // namespace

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

PhVariant PhGradient::toPlain() const {
  auto stops = std::make_shared<List>();
  stops->reserve(_stops.size());
  for (const PhGradientStop &stop : _stops) {
    const PhColor &c = stop.color;
    auto color = std::make_shared<Members>();
    for (size_t i = 0; const float number : {c.r, c.g, c.b, c.a})
      (*color)[kChannels[i++]] = PhVariant(static_cast<double>(number));
    auto made = std::make_shared<Members>();
    (*made)["position"] = PhVariant(static_cast<double>(stop.position));
    (*made)["color"] = PhVariant(std::move(color));
    stops->push_back(PhVariant(std::move(made)));
  }
  auto plain = std::make_shared<Members>();
  (*plain)["stops"] = PhVariant(std::move(stops));
  return PhVariant(std::move(plain));
}

std::optional<PhGradient> PhGradient::fromPlain(const PhVariant &value) {
  if (const auto gradient = value.getAs<PhGradient>())
    return gradient->_stops.empty() ? std::nullopt : std::optional(*gradient);
  const auto plain = value.getAs<Members>();
  const auto at = plain ? plain->find("stops") : Members::iterator();
  const auto list = plain && at != plain->end() ? at->second.getAs<List>()
                                                : std::shared_ptr<List>();
  if (!list)
    return std::nullopt;
  std::vector<PhGradientStop> stops;
  for (const PhVariant &each : *list) {
    const auto stop = each.getAs<Members>();
    if (!stop || !stop->contains("position") || !stop->contains("color"))
      continue;
    const auto position = numberOf(stop->at("position"));
    const auto color = colorOf(stop->at("color"));
    if (position && color)
      stops.push_back({*position, *color});
  }
  return stops.empty() ? std::nullopt
                       : std::optional(PhGradient(std::move(stops)));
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
