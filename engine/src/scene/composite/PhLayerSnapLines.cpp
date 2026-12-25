#include "scene/composite/PhLayerSnapLines.hpp"

#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhGuideLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"

#include <algorithm>
#include <cmath>

namespace {

bool isUnder(const PhLayer *node, std::span<const PhLayer *const> ancestors) {
  for (const PhLayer *n = node; n; n = n->parent())
    if (std::ranges::find(ancestors, n) != ancestors.end())
      return true;
  return false;
}

// A node offers its lines only while it is on screen: something switched off is
// not there to line up with, and pulling towards it would be pulling towards
// nothing the person can see.
bool contributes(const PhLayerComponent &component,
                 std::span<const PhLayer *const> dragged) {
  auto *node = component.layer();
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
      if (!isUnder(guide->layer(), dragged))
        guide->collectSnapLines(outX, outY);
    } else if (auto *canvas = dynamic_cast<PhCanvasLayerComponent *>(object)) {
      if (contributes(*canvas, dragged))
        addLines(*canvas->layer(), true, outX, outY);
    } else if (auto *layer = dynamic_cast<PhRendererLayerComponent *>(object)) {
      if (contributes(*layer, dragged))
        addLines(*layer->layer(), false, outX, outY);
    }
  }
}

PhVector2f phSnapToLayerLines(const PhSceneComposite &scene,
                              std::span<const PhLayer *const> dragged,
                              const PhVector2f &world, float reachPx) {
  std::vector<float> xs;
  std::vector<float> ys;
  phCollectLayerSnapLines(scene, dragged, xs, ys);
  const float reach = reachPx / std::max(scene.viewZoom(), 1e-4f);
  const auto nearest = [reach](const std::vector<float> &lines, float value) {
    float best = value;
    float bestGap = reach;
    for (float line : lines)
      if (const float gap = std::abs(line - value); gap < bestGap) {
        bestGap = gap;
        best = line;
      }
    return best;
  };
  return {nearest(xs, world.x()), nearest(ys, world.y())};
}
