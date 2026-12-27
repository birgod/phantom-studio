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
  PhType<PhReplacedKeys>("ReplacedKeys")
      .module("Animation")
      .constructor<>()
      .property("by", &PhReplacedKeys::by)
      .property("begin", &PhReplacedKeys::begin)
      .property("end", &PhReplacedKeys::end)
      .property("from", &PhReplacedKeys::from)
      .property("to", &PhReplacedKeys::to)
      .property("channels", &PhReplacedKeys::channels)
      .property("way", &PhReplacedKeys::way)
      .meta(PhMeta::OmitWhen, "empty")
      .property("rest", &PhReplacedKeys::rest)
      .meta(PhMeta::OmitWhen, "empty")
      .property("made", &PhReplacedKeys::made);
}

PH_REGISTRATION {
  PhType<PhAnimationTrack>("AnimationTrack")
      .module("Animation")
      .constructor<>()
      .property("path", &PhAnimationTrack::path, &PhAnimationTrack::setPath)
      .property("typeName", &PhAnimationTrack::typeName,
                &PhAnimationTrack::setTypeName)
      .property("channels", &PhAnimationTrack::channels,
                &PhAnimationTrack::setChannels)
      .property("replaced", &PhAnimationTrack::replaced,
                &PhAnimationTrack::setReplaced)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The keys that motions put on it took the place of, for those to "
            "be taken off again")
      .meta(PhMeta::OmitWhen, "empty");
}
