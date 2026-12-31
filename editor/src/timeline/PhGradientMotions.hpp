#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionSteps.hpp"
#include <core/PhGradient.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhObject;
class PhScene;

// Motions of the colours that texts and shapes are filled with, and of the
// lines beside a shape: ordinary keys of their gradients. What is of one colour
// gets a gradient for them.
namespace PhGradientMotions {

using PhMotionSteps::Placed;

// Colours that go together.
struct Scheme {
  const char *id;
  const char *name;
  PhGradient gradient;
};
PH_EDITOR_API std::span<const Scheme> schemes();
PH_EDITOR_API const Scheme *find(std::string_view id);

// Whether the object is, has or has under it a text or a shape with any colour
// of that sort.
PH_EDITOR_API bool takes(PhObject &object);

// Has the colours of each of the objects flow from the start of their gradients
// to the end, or `back`, from `time` of what `owner` plays to its end; for one
// round where little is left of it. When it plays again they are where they
// were, so that they flow on. Where they flow already they turn there.
PH_EDITOR_API Placed flowing(PhScene &scene, PhObject *owner,
                             const std::vector<std::string> &objectIds,
                             bool back, double time, const std::string &name);

// Has them turn into those of a scheme, from how they are at that time.
PH_EDITOR_API Placed changed(PhScene &scene, PhObject *owner,
                             const std::vector<std::string> &objectIds,
                             const Scheme &scheme, double time,
                             const std::string &name);

} // namespace PhGradientMotions
