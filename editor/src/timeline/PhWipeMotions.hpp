#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhMotionSteps.hpp"
#include <math/PhMatrix.hpp>
#include <math/PhTween.hpp>
#include <scene/composite/components/PhWipeLayerComponent.hpp>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhLayer;
class PhObject;
class PhScene;

// Motions that bring a layer in behind an edge that goes over it, or take it
// away so. Each is a Wipe on the layer, set up for it, and two keys that take
// it from its beginning to its end.
namespace PhWipeMotions {

using Kind = PhMotionPresets::Kind;
using PhMotionSteps::Placed;
using Wipe = PhWipeLayerComponent;

struct Motion {
  const char *id;
  const char *name;
  Kind kind;
  double seconds;
  Wipe::Kind wipe = Wipe::Kind::Straight;
  // As it is seen, whichever way the layer is turned.
  float angle = 0.0f;
  int bands = 1;
  bool reverse = false;
};

PH_EDITOR_API std::span<const Motion> all();
PH_EDITOR_API const Motion *find(std::string_view id);

// The layer that is, or that has, `object`; null when that is none a Wipe does
// anything on.
PH_EDITOR_API PhLayer *layerOf(PhObject &object);
// Where it is in the canvas it is on: how that is shown is another matter.
PH_EDITOR_API PhMatrix4f placeOf(const PhLayer &layer);
// The Wipe for it, not on the layer yet and as it is before it begins. It goes
// along the sides of the layer, by the one that is the nearest to its angle.
PH_EDITOR_API std::shared_ptr<Wipe> wipeFor(const Motion &motion,
                                            const PhLayer &layer);

// How a component of a layer is keyed, if it is a Wipe; and what the tracks of
// these motions are called.
std::optional<PhMotionSteps::Keyed> keyedOf(const PhComponent &component);
std::vector<const char *> names();

// The motion for each of the objects that takes it, keyed at `time` of what
// `owner` plays. Where one of its kind begins there or is under way, this one
// takes its place.
PH_EDITOR_API Placed placed(PhScene &scene, PhObject *owner,
                            const std::vector<std::string> &objectIds,
                            const Motion &motion, double time,
                            const std::string &name);

} // namespace PhWipeMotions
