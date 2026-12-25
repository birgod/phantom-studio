#pragma once

#include "core/PhColor.hpp"
#include "core/PhVectorDocument.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhLayer;

// Layers that look as a PhVectorDocument does, made of what a person edits: a
// Shape for each of its shapes, and Groups for what is faded, blurred, cut out
// or masked as one. A Shape has one outline: a hole is a Shape of its own under
// the one it is in, which takes it away (PhShapeMergeLayerComponent).
namespace PhShapeLayers {

// Past so many it is a map or a scan, which nobody edits layer by layer.
constexpr size_t kMostLayers = 5000;

struct How {
  // Of the layer it comes to lie in, in pixels: the page is stretched over it.
  PhVector2f size{0.0f, 0.0f};
  // One for all of it, as PhSvgLayerComponent has it, and what its colours are
  // multiplied by.
  std::optional<PhColor> oneColor;
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
};

struct Made {
  // To go under that layer, each over the ones before. None where there is
  // nothing to see, or too much.
  std::vector<std::unique_ptr<PhLayer>> layers;
  // Where some of it lies past the page: as large as that, to cut them with.
  std::unique_ptr<PhLayer> page;
  // What of it is another now, a sentence each.
  std::vector<std::string> notes;
  bool isTooMuch = false;
};
PH_API Made make(const PhVectorDocument &document, const How &how);

} // namespace PhShapeLayers
