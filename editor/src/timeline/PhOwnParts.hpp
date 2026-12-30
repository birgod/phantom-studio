#pragma once

#include "timeline/PhMotionSteps.hpp"
#include <animation/PhAnimationTrack.hpp>
#include <serialization/PhArchive.hpp>

#include <optional>
#include <string>
#include <vector>

class PhComponent;
class PhObject;

// What of a motion somebody made (PhOwnMotions) moves something that is beside
// the thing itself: the Text Animators and Counters, Wipes and Shines on a
// layer. They are saved as they are set up, with what they are set up for, and
// set up for what they are put on: a longer text takes longer, and what comes
// in from the left does so on a layer that is turned.
namespace PhOwnParts {

struct Part {
  // What its track is called beside the object, where that is what one of the
  // motions there are is called.
  std::string name;
  PhArchive component;
  PhArchive of; // the layer it was on
};

// Whether it is one of them, on a layer.
bool isOne(const PhObject &object);
// Nothing of any other. Its track is called `track`.
std::optional<Part> partOf(PhComponent &component, const std::string &track);

// Whether it does anything on that.
bool fits(const Part &part, PhObject &node);
// It with its `keys`, by the time of the motion, for that. Nothing where it
// does not fit. Without a name where its track has one of its own. Its path is
// empty where that is not what is keyed.
std::optional<PhMotionSteps::Moving>
movingFor(const Part &part, PhObject &node, std::vector<PhAnimationTrack> keys);

} // namespace PhOwnParts
