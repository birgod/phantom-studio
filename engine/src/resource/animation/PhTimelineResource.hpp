#pragma once

#include "animation/PhTimeline.hpp"
#include "core/PhSnapshot.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>

// A timeline as an asset, for several Timeline components to play. What it
// names, it names by the ids of a scene's objects. Replaced whole, as an
// animation clip is (PhAnimationClipResource).
class PH_API PhTimelineResource : public PhResource {
public:
  PhTimelineResource();

  // Never null.
  std::shared_ptr<const PhTimeline> timeline() const { return _timeline.get(); }
  void setTimeline(PhTimeline timeline);

  double duration() const { return timeline()->effectiveDuration(); }

private:
  PhSnapshot<PhTimeline> _timeline;
};
