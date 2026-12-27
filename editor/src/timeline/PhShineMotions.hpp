#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionSteps.hpp"
#include <scene/composite/components/PhShineLayerComponent.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhLayer;
class PhObject;
class PhScene;

// The motion that has a band of light go over a layer: a Shine on it, set up
// for it, and two keys that take that from one side to the other. For the
// layers a Wipe is for (PhWipeMotions::layerOf).
namespace PhShineMotions {

using PhMotionSteps::Placed;
using Shine = PhShineLayerComponent;

inline constexpr const char *kName = "Shine";

// The Shine for it, not on the layer yet and as it is before it begins. It goes
// to the right as it is seen, whichever way the layer is turned, and what is
// all white, or close to it, is darker beside it.
PH_EDITOR_API std::shared_ptr<Shine> shineFor(const PhLayer &layer);

// How a component of a layer is keyed, if it is a Shine.
std::optional<PhMotionSteps::Keyed> keyedOf(const PhComponent &component);

// It for each of the objects that takes it, keyed at `time` of what `owner`
// plays. One that is under way there goes on from there anew, as it was set up.
PH_EDITOR_API Placed placed(PhScene &scene, PhObject *owner,
                            const std::vector<std::string> &objectIds,
                            double time, const std::string &name);

} // namespace PhShineMotions
