#include "PhSnapLines2d.hpp"
#include "PhCanvasComponent2d.hpp"
#include "PhGuideComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhRendererComponent2d.hpp"
#include "PhScene2d.hpp"
#include <algorithm>

namespace {

bool isUnder(const PhNode2d *node, std::span<const PhNode2d *const> ancestors) {
  for (const PhNode2d *n = node; n; n = n->getParent())
    if (std::ranges::find(ancestors, n) != ancestors.end())
      return true;
  return false;
}

// A node offers its lines only while it is on screen: something switched off is
// not there to line up with, and pulling towards it would be pulling towards
// nothing the person can see.
bool contributes(const PhComponent2d &component,
                 std::span<const PhNode2d *const> dragged) {
  auto *node = component.getNode();
  return node && component.isEnabled() && node->isActiveInHierarchy() &&
         !isUnder(node, dragged);
}

void addLines(const PhNode2d &node, bool edges, std::vector<float> &outX,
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

void phCollectSnapLines2d(const PhScene2d &scene,
                          std::span<const PhNode2d *const> dragged,
                          std::vector<float> &outX, std::vector<float> &outY) {
  if (!scene.isSnapEnabled())
    return;

  // One walk, and each component answers for its own node: a plugin that adds
  // a drawable is a layer the day it is added.
  for (auto *object : scene.collectObjects()) {
    if (auto *guide = dynamic_cast<PhGuideComponent2d *>(object)) {
      if (!isUnder(guide->getNode(), dragged))
        guide->collectSnapLines(outX, outY);
    } else if (auto *canvas = dynamic_cast<PhCanvasComponent2d *>(object)) {
      if (contributes(*canvas, dragged))
        addLines(*canvas->getNode(), true, outX, outY);
    } else if (auto *layer = dynamic_cast<PhRendererComponent2d *>(object)) {
      if (contributes(*layer, dragged))
        addLines(*layer->getNode(), false, outX, outY);
    }
  }
}
