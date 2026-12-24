#include "scene/composite/components/PhShapeEditLayerComponent.hpp"

#include "math/PhMatrix.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerSnapLines.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

static constexpr float kHitRadiusPx = 9.0f;
static constexpr float kSnapThresholdPx = 10.0f; // snap reach, viewport px

namespace {
PhVector2f transformPoint2d(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}
PhVector2f transformVector2d(const PhMatrix4f &m, const PhVector2f &v) {
  return {m(0, 0) * v.x() + m(0, 1) * v.y(), m(1, 0) * v.x() + m(1, 1) * v.y()};
}
} // namespace

bool PhShapeEditLayerComponent::onEvent(const PhEvent &event) {
  // Nothing to edit, or a locked node: leave the event to the picker below.
  if (!hasTarget())
    return false;
  if (auto *node = layer(); node && node->isLockedInHierarchy())
    return false;
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  return false;
}

bool PhShapeEditLayerComponent::doubleClick(const PhVector2f &viewportMouse) {
  auto *node = layer();
  return hasTarget() && !(node && node->isLockedInHierarchy()) &&
         onDoubleClick(viewportMouse);
}

PhVector2f
PhShapeEditLayerComponent::localToWorld(const PhVector2f &local) const {
  auto *node = layer();
  return node ? transformPoint2d(node->renderMatrix(), local) : local;
}

PhVector2f
PhShapeEditLayerComponent::worldToLocal(const PhVector2f &world) const {
  auto *node = layer();
  return node ? transformPoint2d(node->renderMatrix().inverse(), world) : world;
}

PhVector2f PhShapeEditLayerComponent::worldVectorToLocal(
    const PhVector2f &worldDelta) const {
  auto *node = layer();
  return node ? transformVector2d(node->renderMatrix().inverse(), worldDelta)
              : worldDelta;
}

PhVector2f
PhShapeEditLayerComponent::localToViewport(const PhVector2f &local) const {
  auto *node = layer();
  auto *scene = node ? static_cast<PhSceneComposite *>(node->scene()) : nullptr;
  if (!scene)
    return {};
  const PhVector2f world = transformPoint2d(node->renderMatrix(), local);
  const float centerX = scene->viewportWidth() * 0.5f;
  const float centerY = scene->viewportHeight() * 0.5f;
  const float zoom = scene->viewZoom();
  return {world.x() * zoom + centerX + scene->viewOffsetX(),
          -world.y() * zoom + centerY + scene->viewOffsetY()};
}

PhVector2f PhShapeEditLayerComponent::viewportToLocal(float viewportX,
                                                      float viewportY) const {
  auto *node = layer();
  auto *scene = node ? static_cast<PhSceneComposite *>(node->scene()) : nullptr;
  if (!scene)
    return {};
  const PhVector2f world = scene->viewportToWorld(viewportX, viewportY);
  return transformPoint2d(node->renderMatrix().inverse(), world);
}

void PhShapeEditLayerComponent::selectPointsInRect(
    const PhVector2f &viewportCorner0, const PhVector2f &viewportCorner1,
    bool add) {
  const PhVector2f lo(std::min(viewportCorner0.x(), viewportCorner1.x()),
                      std::min(viewportCorner0.y(), viewportCorner1.y()));
  const PhVector2f hi(std::max(viewportCorner0.x(), viewportCorner1.x()),
                      std::max(viewportCorner0.y(), viewportCorner1.y()));
  std::vector<int> inside;
  const std::vector<PhVector2f> points = controlPoints();
  for (size_t i = 0; i < points.size(); ++i) {
    const PhVector2f p = localToViewport(points[i]);
    if (p.x() >= lo.x() && p.x() <= hi.x() && p.y() >= lo.y() &&
        p.y() <= hi.y())
      inside.push_back(static_cast<int>(i));
  }
  selectPoints(std::move(inside), add);
}

int PhShapeEditLayerComponent::hitTest(const PhVector2f &viewportMouse) const {
  const std::vector<PhVector2f> points = controlPoints();
  int best = -1;
  float bestDist = kHitRadiusPx;
  for (size_t i = 0; i < points.size(); ++i) {
    const PhVector2f handle = localToViewport(points[i]);
    const float d = std::hypot(viewportMouse.x() - handle.x(),
                               viewportMouse.y() - handle.y());
    if (d <= bestDist) {
      bestDist = d;
      best = static_cast<int>(i);
    }
  }
  return best;
}

PhVector2f PhShapeEditLayerComponent::snapLocalToLines(const PhVector2f &local,
                                                       bool disableSnap) const {
  auto *node = layer();
  auto *scene =
      node ? dynamic_cast<PhSceneComposite *>(node->scene()) : nullptr;
  if (disableSnap || !scene)
    return local;

  std::vector<float> xs;
  std::vector<float> ys;
  const PhLayer *dragged[] = {node};
  phCollectLayerSnapLines(*scene, dragged, xs, ys);
  if (xs.empty() && ys.empty())
    return local;

  const float zoom = std::max(scene->viewZoom(), 1e-4f);
  const float threshold = kSnapThresholdPx / zoom;
  auto nearest = [threshold](const std::vector<float> &lines, float value) {
    float best = value;
    float bestGap = threshold;
    for (float line : lines)
      if (const float gap = std::abs(line - value); gap < bestGap) {
        bestGap = gap;
        best = line;
      }
    return best;
  };
  const PhVector2f world = localToWorld(local);
  return worldToLocal({nearest(xs, world.x()), nearest(ys, world.y())});
}
