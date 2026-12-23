#pragma once

#include "reflection/PhApi.hpp"

#include <optional>
#include <vector>

// The tempo of what is tapped along with the music. It is that of the last few
// taps together, so each one makes it more exact: a single one is only as good
// as the frame it was seen in.
//
// After a pause, or at another speed, it is another tempo and begins anew. Two
// at almost the same moment are one, by a finger or a switch that bounced.
class PH_API PhTapTempo {
public:
  // At a moment, in seconds. The taps in a minute; nothing for the first.
  std::optional<double> tap(double seconds);
  void reset() { _taps.clear(); }

private:
  std::vector<double> _taps; // oldest first
};
