#pragma once

#include "common/PhEditorApi.hpp"
#include <animation/PhAnimationChannel.hpp>

#include <functional>
#include <span>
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

// ── Curves that no key has ───────────────────────────────────────────────────

// A number by the time.
using Curve = std::function<double(double)>;
// The keys that several go by, all of them at the same times: at each of
// `times`, which are in order and where one may bend at once, and as many
// between them as it takes to be no farther off than `tolerance`. There are
// none for the last time, which they lead to.
PH_EDITOR_API std::vector<std::vector<PhKeyframe>>
along(std::span<const Curve> curves, std::span<const double> times,
      double tolerance);
// Where the way of an ease bends at once, as parts of its time.
PH_EDITOR_API std::vector<double> bendsOf(PhTweenEasing easing);

// Has the keys of a channel say of themselves how they go on, with the curve as
// it is: what is under way is known by those.
void sayHow(PhAnimationChannel &channel);
} // namespace PhKeyCuts
