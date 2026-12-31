#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhMotionSteps.hpp"
#include <animation/PhTimeline.hpp>
#include <math/PhTween.hpp>

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhComponent;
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

// Those of an object that are none of `done` and may be changed, which they are
// then, each with how much later than the first it begins.
void eachShape(PhObject &object, std::vector<PhLayer *> &done,
               const std::function<void(PhLayer &layer, double after)> &draw);
// The same of any `layers` that are of an object.
void eachOf(PhObject &object, std::vector<PhLayer *> layers,
            std::vector<PhLayer *> &done,
            const std::function<void(PhLayer &layer, double after)> &draw);

// ── One that somebody made ───────────────────────────────────────────────────

// Whether a key of `path` is of how the lines or the fills of a shape are
// drawn.
bool isDrawing(const PhObject &object, const std::string &path);

// For any shape: where its lines begin and end as parts of them, and how wide
// they are and how much of the fills is seen as many times of that.
struct Own {
  // With a track for each line and each fill, whose targets those words are. In
  // seconds from its beginning, where each property has a key.
  PhTimeline keys;
  double after = 0.0; // how much later than the motion it is a part of
  bool comes = true;  // the shape is as it is by itself in the end
  // It was drawn by a line that it does not have by itself, whose width goes by
  // the widest it was; and whether it had a fill.
  bool isLineOnlyThere = false;
  bool hasFill = false;
};

// Of the keys that are of drawing a shape: whether they say by themselves if it
// comes or goes, and which it is, or is most likely. Nothing where there are
// none. `componentOf` answers what a target is.
struct Side {
  bool isKnown, comes;
};
using ComponentOf = std::function<PhComponent *(const std::string &target)>;
PH_EDITOR_API std::optional<Side> sideOf(const PhTimeline &timeline,
                                         const PhKeyEdits::Keys &keys,
                                         const ComponentOf &componentOf);
// The motion those are; where they do not say it by themselves it is one that
// comes as `comes` says.
std::optional<Own> made(const PhTimeline &timeline,
                        const PhKeyEdits::Keys &keys, bool comes,
                        const ComponentOf &componentOf);
// Keys it on the shapes of an object that are none of `done`, where they are
// then, while `timeline` is being edited. What is set besides goes to
// `settings`.
void put(PhTimeline &timeline, PhObject *owner, PhObject &object,
         const Own &motion, double time, std::vector<PhLayer *> &done,
         PhKeyEdits::Keys &placed, std::vector<PhScenePropertyEdit> &settings);
} // namespace PhShapeMotions
