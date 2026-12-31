#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionSteps.hpp"
#include <core/PhGradient.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhLayerComponent;
class PhObject;
class PhScene;

// Motions of the colours that texts and shapes are filled with, and of the
// lines around letters and beside a shape: ordinary keys of their gradients.
// What is of one colour gets a gradient for them.
namespace PhGradientMotions {

using PhMotionSteps::Placed;
using Fill = PhShapeLayerComponent::Fill;
using Spread = PhShapeLayerComponent::Spread;

// What is filled or drawn in colours: a text or the line around its letters, a
// shape, or a fill or a line beside it. And what its properties are called.
struct Painted {
  PhLayerComponent *component;
  Fill fill;
  Spread spread;
  const char *fillPath;
  const char *colorPath;
  const char *gradientPath;
  // Before what else there is of the gradient, as where it starts.
  std::string gradientPrefix = "gradient";

  std::string spreadPath() const { return gradientPrefix + "Spread"; }
  std::string offsetPath() const { return gradientPrefix + "Offset"; }
  bool isOfGradient(std::string_view path) const {
    return path == gradientPath || path.starts_with(gradientPrefix);
  }
  bool hasGradient() const { return fill != Fill::Solid && fill != Fill::None; }
  // How far its colours are moved on for all to be as it was; 0 where that is
  // never so.
  double round() const;
};
// Those of a component, the one that is most of it first. A line that a text
// has none of is not there.
std::vector<Painted> paintedBy(PhLayerComponent &component);
// What a gradient that ends at its ends does past them for its colours to flow
// without an edge.
Spread spreadToFlow(const PhGradient &gradient, bool isKeyed);
// With as much less opacity.
PhGradient faded(const PhGradient &gradient, float opacity);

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
