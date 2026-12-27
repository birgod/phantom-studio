#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionSteps.hpp"
#include <scene/composite/components/PhShapeLayerComponent.hpp>

#include <span>
#include <string>
#include <vector>

class PhLayer;
class PhObject;
class PhScene;

// Motions that turn one Shape into another: ordinary keys of its path, and
// where the other is a layer, also of where that is, how large, and what its
// fill and its line are, so that it is that in the end.
namespace PhMorphMotions {

using PhMotionSteps::Placed;
using Shape = PhShapeLayerComponent;

// Those that are always there. The shape stays where it is, and as large.
struct Plain {
  const char *id;
  const char *name;
  Shape::Kind kind;
  int points = 0;
};
PH_EDITOR_API std::span<const Plain> plain();

// The Shape of the layer that is, or that has, `object`, or null.
PH_EDITOR_API Shape *shapeOf(PhObject &object);

struct Other {
  std::string id; // of its layer
  std::string name;
};
// The layers with a Shape that the objects can turn into: those of the same
// canvas, but not the objects themselves, in the order they are drawn in. A
// line turns only into another, and so does what is closed.
PH_EDITOR_API std::vector<Other>
othersFor(PhScene &scene, const std::vector<std::string> &objectIds);
// Whether any of the objects can turn into one of the plain ones.
PH_EDITOR_API bool takesPlain(PhScene &scene,
                              const std::vector<std::string> &objectIds);

// The motion for each of the objects that has a Shape, from how it is at `time`
// of what `owner` plays, `into` being the id of a plain one or of a layer. That
// layer is not shown any longer: they are in its place. Where one is under way
// this one takes over.
PH_EDITOR_API Placed placed(PhScene &scene, PhObject *owner,
                            const std::vector<std::string> &objectIds,
                            const std::string &into, double time,
                            const std::string &name);

} // namespace PhMorphMotions
