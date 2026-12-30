#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhKeyEdits.hpp"
#include "timeline/PhShapeMotions.hpp"
#include <animation/PhTimeline.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <optional>
#include <string>
#include <vector>

class PhLayer;
class PhObject;

// What of a motion somebody made (PhOwnMotions) changes how a shape looks: its
// colours, its corners, its path and whatever else can be keyed of it but how
// it is drawn (PhShapeMotions). It is put on another by what that is by itself:
// one that turns white and back turns white and back, whatever colour it has.
namespace PhShapeLooks {

using PhShapeMotions::ComponentOf;
using PhShapeMotions::Side;

struct Own {
  // As they were keyed, in seconds from its beginning, with tracks for the
  // Shape, for each line and for each fill beside it. A target is "shape",
  // "line" or "fill" and a number from 0 on; a name says how those are to be
  // taken: "comes" where the shape is by itself as with the last keys.
  PhTimeline keys;
  double after = 0.0; // how much later than the motion it is a part of
  double side = 0.0;  // the shorter one of the layer, which corners go by
};

// Whether a key of `path` is of that.
bool isLook(PhObject &object, const std::string &path);

// Of the keys that are: whether it makes no difference if they come to how the
// shape is by itself or start from it, and which it is most likely. Nothing
// where there are none.
PH_EDITOR_API std::optional<Side> sideOf(const PhTimeline &timeline,
                                         const PhKeyEdits::Keys &keys,
                                         const ComponentOf &componentOf);
// What those are, of one layer; each as is most likely where `comes` is not
// said. Nothing where nothing changes.
std::optional<Own> made(const PhTimeline &timeline,
                        const PhKeyEdits::Keys &keys, std::optional<bool> comes,
                        const ComponentOf &componentOf);

// Whether a shape of the object has anything of that.
bool takes(const Own &own, PhObject &object);
// Keys it on the shapes of an object that are none of `done`, as
// PhShapeMotions::put does.
void put(PhTimeline &timeline, PhObject *owner, PhObject &object,
         const Own &own, double time, std::vector<PhLayer *> &done,
         PhKeyEdits::Keys &placed, std::vector<PhScenePropertyEdit> &settings);

} // namespace PhShapeLooks
