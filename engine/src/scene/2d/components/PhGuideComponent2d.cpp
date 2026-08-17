#include "PhGuideComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhPrimitiveBatch.hpp"
#include "PhReflection.hpp"
#include "PhScene2d.hpp"
#include <algorithm>
#include <cmath>

namespace {
constexpr float kLineWidthPx = 1.0f;
} // namespace

struct PhGuideComponent2d::Impl {
  int rows = 2;
  int columns = 2;
  PhColor color{0.35f, 0.75f, 1.0f, 0.55f};
  bool snapEnabled = true;
  float snapDistance = 8.0f;
  PhPrimitiveBatch batch;
};

PhGuideComponent2d::PhGuideComponent2d() : _impl(std::make_unique<Impl>()) {}
PhGuideComponent2d::~PhGuideComponent2d() = default;

void PhGuideComponent2d::setRows(int rows) {
  rows = std::max(1, rows);
  if (_impl->rows == rows)
    return;
  _impl->rows = rows;
  notifyPropertyChanged("rows");
}
int PhGuideComponent2d::getRows() const { return _impl->rows; }

void PhGuideComponent2d::setColumns(int columns) {
  columns = std::max(1, columns);
  if (_impl->columns == columns)
    return;
  _impl->columns = columns;
  notifyPropertyChanged("columns");
}
int PhGuideComponent2d::getColumns() const { return _impl->columns; }

void PhGuideComponent2d::setColor(const PhColor &color) {
  if (_impl->color == color)
    return;
  _impl->color = color;
  notifyPropertyChanged("color");
}
PhColor PhGuideComponent2d::getColor() const { return _impl->color; }

void PhGuideComponent2d::setSnapEnabled(bool enabled) {
  if (_impl->snapEnabled == enabled)
    return;
  _impl->snapEnabled = enabled;
  notifyPropertyChanged("snapEnabled");
}
bool PhGuideComponent2d::isSnapEnabled() const { return _impl->snapEnabled; }

void PhGuideComponent2d::setSnapDistance(float distance) {
  distance = std::max(0.0f, distance);
  if (_impl->snapDistance == distance)
    return;
  _impl->snapDistance = distance;
  notifyPropertyChanged("snapDistance");
}
float PhGuideComponent2d::getSnapDistance() const {
  return _impl->snapDistance;
}

void PhGuideComponent2d::collectSnapLines(std::vector<float> &outX,
                                          std::vector<float> &outY) const {
  auto *node = getNode();
  if (!node || !_impl->snapEnabled || !node->isActiveInHierarchy())
    return;

  // The lattice includes its own outer edges: the outside of a video wall is
  // as much a line to land on as any seam inside it.
  const PhVector2f size = node->size();
  const PhVector2f pivot = node->pivot();
  const PhMatrix4f world = node->getWorldMatrix();
  const float left = -pivot.x() * size.x();
  const float bottom = -pivot.y() * size.y();

  for (int c = 0; c <= _impl->columns; ++c) {
    const float x = left + size.x() * static_cast<float>(c) /
                               static_cast<float>(_impl->columns);
    outX.push_back(world(0, 0) * x + world(0, 3));
  }
  for (int r = 0; r <= _impl->rows; ++r) {
    const float y = bottom + size.y() * static_cast<float>(r) /
                                 static_cast<float>(_impl->rows);
    outY.push_back(world(1, 1) * y + world(1, 3));
  }
}

void PhGuideComponent2d::renderOverlay(PhGpuCommandBuffer &cb,
                                       const PhMatrix4f &ortho) {
  auto *node = getNode();
  if (!node || !node->isActiveInHierarchy())
    return;

  const PhVector2f size = node->size();
  const PhVector2f pivot = node->pivot();
  const float left = -pivot.x() * size.x();
  const float bottom = -pivot.y() * size.y();
  const float right = left + size.x();
  const float top = bottom + size.y();

  const PhMatrix4f viewProjection = ortho * node->getWorldMatrix();
  auto &batch = _impl->batch;
  batch.setDepthFormat(PhGpuTextureFormat::Unknown);
  batch.clear();

  for (int c = 0; c <= _impl->columns; ++c) {
    const float x = left + size.x() * static_cast<float>(c) /
                               static_cast<float>(_impl->columns);
    batch.addLine({x, bottom, 0.0f}, {x, top, 0.0f}, kLineWidthPx,
                  _impl->color);
  }
  for (int r = 0; r <= _impl->rows; ++r) {
    const float y = bottom + size.y() * static_cast<float>(r) /
                                 static_cast<float>(_impl->rows);
    batch.addLine({left, y, 0.0f}, {right, y, 0.0f}, kLineWidthPx,
                  _impl->color);
  }

  auto *scene = dynamic_cast<PhScene2d *>(node->getScene());
  if (!scene)
    return;
  batch.flush(cb, viewProjection, static_cast<float>(scene->getViewportWidth()),
              static_cast<float>(scene->getViewportHeight()));
}

void PhGuideComponent2d::onStart() {
  auto *node = getNode();
  if (auto *scene =
          node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr)
    scene->addPriorityEventHandler(this);
}

void PhGuideComponent2d::onStop() {
  auto *node = getNode();
  if (auto *scene =
          node ? dynamic_cast<PhScene2d *>(node->getScene()) : nullptr)
    scene->removePriorityEventHandler(this);
}

PhVector2f phSnapToGuides(const PhScene2d &scene, const PhVector2f &world) {
  std::vector<float> xs;
  std::vector<float> ys;
  float distance = 0.0f;
  for (auto *object : scene.collectObjects()) {
    auto *guide = dynamic_cast<PhGuideComponent2d *>(object);
    if (!guide || !guide->isEnabled())
      continue;
    guide->collectSnapLines(xs, ys);
    distance = std::max(distance, guide->getSnapDistance());
  }
  if (distance <= 0.0f)
    return world;

  // Each axis on its own: an edge that has found its column is still free to
  // slide up and down it.
  auto nearest = [&](const std::vector<float> &lines, float value) {
    float best = value;
    float bestGap = distance;
    for (float line : lines)
      if (const float gap = std::fabs(line - value); gap < bestGap) {
        bestGap = gap;
        best = line;
      }
    return best;
  };
  return {nearest(xs, world.x()), nearest(ys, world.y())};
}

PH_REGISTRATION {
  PhType<PhGuideComponent2d>("GuideComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Guide")
      .type_meta(PhMeta::PresetCategory, "Output")
      .type_meta(PhMeta::Unique, true)
      .property("rows", &PhGuideComponent2d::getRows,
                &PhGuideComponent2d::setRows)
      .meta(PhMeta::Min, 1)
      .property("columns", &PhGuideComponent2d::getColumns,
                &PhGuideComponent2d::setColumns)
      .meta(PhMeta::Min, 1)
      .property("color", &PhGuideComponent2d::getColor,
                &PhGuideComponent2d::setColor)
      .property("snapEnabled", &PhGuideComponent2d::isSnapEnabled,
                &PhGuideComponent2d::setSnapEnabled)
      .property("snapDistance", &PhGuideComponent2d::getSnapDistance,
                &PhGuideComponent2d::setSnapDistance)
      .meta(PhMeta::Min, 0);
}
