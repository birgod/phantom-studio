#include "scene/composite/PhLayerSnapLines.hpp"

#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhGuideLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"

#include <algorithm>

namespace {

bool isUnder(const PhLayer *node, std::span<const PhLayer *const> ancestors) {
  for (const PhLayer *n = node; n; n = n->getParent())
    if (std::ranges::find(ancestors, n) != ancestors.end())
      return true;
  return false;
}

// A node offers its lines only while it is on screen: something switched off is
// not there to line up with, and pulling towards it would be pulling towards
// nothing the person can see.
bool contributes(const PhLayerComponent &component,
                 std::span<const PhLayer *const> dragged) {
  auto *node = component.getLayer();
  return node && component.isEnabled() && node->isActiveInHierarchy() &&
         !isUnder(node, dragged);
}

void addLines(const PhLayer &node, bool edges, std::vector<float> &outX,
              std::vector<float> &outY) {
  const PhRectf bounds = node.worldBounds();
  outX.push_back(bounds.center().x());
  outY.push_back(bounds.center().y());
  if (!edges)
    return;
  outX.push_back(bounds.min().x());
  outX.push_back(bounds.max().x());
  outY.push_back(bounds.min().y());
  outY.push_back(bounds.max().y());
}

} // namespace

void phCollectLayerSnapLines(const PhSceneComposite &scene,
                             std::span<const PhLayer *const> dragged,
                             std::vector<float> &outX,
                             std::vector<float> &outY) {
  if (!scene.isSnapEnabled())
    return;

  // One walk, and each component answers for its own node: a plugin that adds
  // a drawable is a layer the day it is added.
  for (auto *object : scene.collectObjects()) {
    if (auto *guide = dynamic_cast<PhGuideLayerComponent *>(object)) {
      if (!isUnder(guide->getLayer(), dragged))
        guide->collectSnapLines(outX, outY);
    } else if (auto *canvas = dynamic_cast<PhCanvasLayerComponent *>(object)) {
      if (contributes(*canvas, dragged))
        addLines(*canvas->getLayer(), true, outX, outY);
    } else if (auto *layer = dynamic_cast<PhRendererLayerComponent *>(object)) {
      if (contributes(*layer, dragged))
        addLines(*layer->getLayer(), false, outX, outY);
    }
  }
}
