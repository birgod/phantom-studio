#pragma once

#include "common/PhEditorApi.hpp"
#include <animation/PhAnimationChannel.hpp>

#include <functional>
#include <vector>

// Has something else begin in the middle of an animation, with what was there
// until then as it was: its curve is cut there, and not bent to end there.
namespace PhKeyCuts {

struct Cut {
  // All before the time. They no longer depend on what comes after them, which
  // is to be a key at that time with the value there is then.
  std::vector<PhKeyframe> keys;
  double inTangent = 0.0; // for that key
};

// `keyAt` answers a key with the value there is at a time, for one or more that
// have to be in between: handles are like every cubic, and like others only by
// parts, which no one sees where they meet.
PH_EDITOR_API Cut before(const PhAnimationChannel &channel, double time,
                         const std::function<PhKeyframe(double)> &keyAt);

} // namespace PhKeyCuts
