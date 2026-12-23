#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

class PhTimeline;

// What one property of an object did for a while, taken down as a timeline
// played (PhTimelinePlayer::setRecording).
struct PH_API PhTimelineTake {
  std::string target; // the object, as PhTimelineTrack::target names it
  std::string path;
  std::string typeName; // names the value adapter the numbers are of
  struct Sample {
    double time = 0.0; // on the timeline
    std::vector<double> numbers;
  };
  std::vector<Sample> samples; // in the order of time

  // Makes keys of it, in the first Animation track that keys the property of
  // the target: in place of those it had for that while, and no more of them
  // than it takes to show what it did. False when there is no such track.
  bool writeTo(PhTimeline &timeline) const;
};