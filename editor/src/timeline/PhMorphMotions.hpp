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
// fill and its line are, so that it is that in the end. The same for all the
// shapes in a layer, and into them (PhMorphPieces says which becomes which):
// where there are too few, copies of them come to lie beside them, and where
// there are too many several become one and all but that are hidden then. A
// hole opens from a point, and closes to one.
//
// A text and an SVG are of shapes as well. As one of them turns into something
// it stays what it is, to be edited and animated, until then: from there on
// shapes under it are drawn instead, which are of what it is as this is made.
// So it is with a single shape that turns into several, for all of them to go
// on with it into the next.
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
  bool isGroup = false; // of shapes, and none itself
};
// The layers with a Shape, a text or an SVG, or with some under them, that the
// objects can turn into: those of the same canvas, but not the objects
// themselves nor a group that they are in or that is in them, in the order they
// are drawn in. A line turns only into another, and so does what is closed.
PH_EDITOR_API std::vector<Other>
othersFor(PhScene &scene, const std::vector<std::string> &objectIds);
// Whether any of the objects can turn into one of the plain ones.
PH_EDITOR_API bool takesPlain(PhScene &scene,
                              const std::vector<std::string> &objectIds);

// The motion for each of the objects that has any of these, or some under it,
// from how it is at `time` of what `owner` plays, `into` being the id of a
// plain one, for a Shape alone, or of a layer. That layer is not shown any
// longer: they are in its place. Where one is under way this one takes over.
PH_EDITOR_API Placed placed(PhScene &scene, PhObject *owner,
                            const std::vector<std::string> &objectIds,
                            const std::string &into, double time,
                            const std::string &name);

} // namespace PhMorphMotions
