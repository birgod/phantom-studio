#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include "PhTimeline.hpp"
#include <string>

// Asset wrapper for a reusable multi-track timeline. Holds a PhTimeline (the
// pure concept) and gives it residency + asset identity so multiple timeline
// players can share it. Authored timelines are stored as reflected instance
// data (.res).
class PH_API PhTimelineResource : public PhResource {
public:
  PhTimelineResource() = default;

  const PhTimeline &timeline() const { return _timeline; }
  PhTimeline &timeline() { return _timeline; }
  PhTimeline getTimeline() const { return _timeline; }
  void setTimeline(PhTimeline timeline);

  double duration() const { return _timeline.effectiveDuration(); }

  bool loadSource(const std::string &path) override;

private:
  PhTimeline _timeline;
};
