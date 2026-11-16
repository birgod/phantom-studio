#include "animation/PhAnimationTrack.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

PhAnimationValueAdapter *PhAnimationTrack::adapter() const {
  if (auto *a = PhAnimationAdapterRegistry::find(_typeName))
    return a;
  return PhAnimationAdapterRegistry::scalarFallback();
}

PhAnimationChannel &PhAnimationTrack::channel(size_t index) {
  if (index >= _channels.size())
    _channels.resize(index + 1);
  return _channels[index];
}

void PhAnimationTrack::ensureChannels(size_t count) {
  if (_channels.size() < count)
    _channels.resize(count);
}

double PhAnimationTrack::endTime() const {
  double end = 0.0;
  for (const auto &c : _channels)
    end = std::max(end, c.endTime());
  return end;
}

bool PhAnimationTrack::empty() const {
  for (const auto &c : _channels)
    if (!c.empty())
      return false;
  return true;
}

PhVariant PhAnimationTrack::sample(double time) const {
  if (_channels.empty())
    return {};
  return adapter()->sample(_channels, time);
}

PH_REGISTRATION {
  PhType<PhAnimationTrack>("AnimationTrack")
      .module("Animation")
      .constructor<>()
      .property("path", &PhAnimationTrack::path, &PhAnimationTrack::setPath)
      .property("typeName", &PhAnimationTrack::typeName,
                &PhAnimationTrack::setTypeName)
      .property("channels", &PhAnimationTrack::getChannels,
                &PhAnimationTrack::setChannels);
}
