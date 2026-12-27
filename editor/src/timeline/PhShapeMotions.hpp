#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhMotionSteps.hpp"
#include <math/PhTween.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhLayer;
class PhObject;
class PhScene;

// Motions that draw the lines of Shapes, and have their fills come once those
// are there: ordinary keys of the Shape and of the lines and fills beside it. A
// shape that has no line gets one of the colour it is filled with, which is
// gone again when the fill is there.
namespace PhShapeMotions {

using Kind = PhMotionPresets::Kind;
using PhMotionSteps::Placed;

struct Motion {
  const char *id;
  const char *name;
  Kind kind;
  double seconds;
  PhTweenEasing easing;
  // Where the line that is seen begins and ends, from the first key to the
  // last, as a part of the one there is.
  struct Way {
    double from, to;
  };
  Way start, end;
};

PH_EDITOR_API std::span<const Motion> all();
PH_EDITOR_API const Motion *find(std::string_view id);

// Whether a layer has a Shape of its own that draws something.
bool hasAnyToDraw(const PhLayer &layer);

// The layers with a Shape to draw: the one that is, or that has, `object`, or
// else those under it in the order they are drawn in.
PH_EDITOR_API std::vector<PhLayer *> shapesOf(PhObject &object);

// The motion for each of the objects that has any, keyed at `time` of what
// `owner` plays; for the shapes under one of them one a little after the other.
// Where one begins there or is under way, this one takes its place.
PH_EDITOR_API Placed placed(PhScene &scene, PhObject *owner,
                            const std::vector<std::string> &objectIds,
                            const Motion &motion, double time,
                            const std::string &name);

} // namespace PhShapeMotions
