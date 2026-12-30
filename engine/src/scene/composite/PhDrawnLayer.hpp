#pragma once

#include "core/PhVectorPath.hpp" // PhVectorTransform
#include "math/PhVector.hpp"

#include <memory>
#include <string_view>

class PhLayer;
class PhSceneComposite;

// What a tool draws in the editor's view goes into the canvas it began on.
struct PhDrawnLayer {
  PhLayer *parent = nullptr;
  // From the world into its frame.
  PhVectorTransform toParent = PhVectorTransforms::kIdentity;

  // The root without a canvas.
  static PhDrawnLayer at(PhSceneComposite &scene, const PhVector2f &world);

  // Puts it in front there, named after `name`, as one undoable step.
  PhLayer *add(PhSceneComposite &scene, std::unique_ptr<PhLayer> made,
               std::string_view name) const;
};
