#include "scene/3d/components/PhSplineComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <utility>

namespace {

const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kPointRadiusPx = 10.0f;
constexpr float kLineRadiusPx = 6.0f;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

// In pixels; nothing for what is behind the camera.
std::optional<PhVector2f> onScreen(const PhPickContext &context,
                                   const PhVector3f &point) {
  const auto clip = context.viewProjection *
                    PhVector4f(point.x(), point.y(), point.z(), 1.0f);
  if (!(clip(3) > 1e-6f))
    return std::nullopt;
  return PhVector2f(
      (clip(0) / clip(3) * 0.5f + 0.5f) * context.viewportWidth,
      (0.5f - clip(1) / clip(3) * 0.5f) * context.viewportHeight);
}

} // namespace

// ── A point ──────────────────────────────────────────────────────────────────

void PhSplinePointComponent3d::setCorner(bool corner) {
  if (_corner == corner)
    return;
  _corner = corner;
  notifyPropertyChanged("corner");
}

void PhSplinePointComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhMatrix4f world = node()->worldMatrix();
  const PhVector3f at = originOf(world);
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;
  context.batch.addPoint(at, context.selected ? 11.0f : 8.0f, color);
  // Which way up it holds what is on the path.
  if (!context.selected)
    return;
  const PhVector3f up(world(0, 1), world(1, 1), world(2, 1));
  if (const float length = up.norm(); length > 0.0f)
    context.batch.addLine(
        at, at + up * (30.0f * context.worldPerPixel(at) / length), 2.0f,
        color);
}

float PhSplinePointComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(originOf(node()->worldMatrix()),
                                    kPointRadiusPx)
                : -1.0f;
}

bool PhSplinePointComponent3d::pickRect(
    const PhRectPickContext &context) const {
  return node() && context.containsPoint(originOf(node()->worldMatrix()));
}

// ── The spline ───────────────────────────────────────────────────────────────

PhSplineComponent3d::PhSplineComponent3d() { _status.setOwner(this); }
PhSplineComponent3d::~PhSplineComponent3d() = default;

PhSplineComponent3d *PhSplineComponent3d::on(const PhNode3d *node) {
  auto *spline = node ? node->getComponent<PhSplineComponent3d>() : nullptr;
  return spline && spline->isEnabled() ? spline : nullptr;
}

void PhSplineComponent3d::setClosed(bool closed) {
  if (_closed == closed)
    return;
  _closed = closed;
  notifyPropertyChanged("closed");
}
void PhSplineComponent3d::setUpright(bool upright) {
  if (_upright == upright)
    return;
  _upright = upright;
  notifyPropertyChanged("upright");
}

std::vector<PhNode3d *> PhSplineComponent3d::points() const {
  std::vector<PhNode3d *> points;
  for (size_t i = 0; node() && i < node()->childCount(); ++i) {
    PhNode3d *child = node()->getChild(i);
    if (!child || !child->isActive())
      continue;
    const auto *point = child->getComponent<PhSplinePointComponent3d>();
    if (point && point->isEnabled())
      points.push_back(child);
  }
  return points;
}

PhSplineShape3d PhSplineComponent3d::shape(const PhMatrix4f &to) const {
  PhSplineShape3d shape;
  shape.closed = _closed;
  shape.upright = _upright;
  for (const PhNode3d *each : points()) {
    const Eigen::Matrix4f place =
        to.toEigen() * each->transform().toMatrix().toEigen();
    // One that is nowhere would take the whole line with it.
    if (!place.allFinite())
      continue;
    const Eigen::Matrix3f linear = place.topLeftCorner<3, 3>();
    PhSplinePoint3d point;
    point.position =
        PhVector3f(Eigen::Vector3f(place.topRightCorner<3, 1>()));
    if (const Eigen::Vector3f up = linear.col(1); up.norm() > 1e-9f)
      point.up = PhVector3f(Eigen::Vector3f(up.normalized()));
    point.size = linear.colwise().norm().mean();
    point.corner = each->getComponent<PhSplinePointComponent3d>()->isCorner();
    shape.points.push_back(point);
  }
  return shape;
}

bool PhSplineComponent3d::update(std::shared_ptr<const PhSplinePath3d> &path,
                                 PhSplineShape3d shape) {
  if (path && path->shape() == shape)
    return false;
  path = std::make_shared<const PhSplinePath3d>(std::move(shape));
  return true;
}

std::shared_ptr<const PhSplinePath3d> PhSplineComponent3d::path() const {
  update(_path, shape(node() ? node()->worldMatrix() : PhMatrix4f::Identity()));
  return _path;
}

void PhSplineComponent3d::lateUpdateContent() {
  const auto now = path();
  const size_t count = now->shape().points.size();
  if (now->isValid())
    _status.ok(std::format("{} points, {:.2f} m.", count, now->length()));
  else if (count < 2)
    _status.info("Add two or more nodes with a Spline Point right under this "
                 "one: Add Spline Point in this card's menu.");
  else
    _status.warning("Its points are all in one place.");
}

void PhSplineComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;
  const auto now = path();
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;
  if (!now->isValid()) {
    context.batch.addPoint(originOf(node()->worldMatrix()), 8.0f, color);
    return;
  }
  const auto line = now->polyline();
  context.batch.addPolyline(line.data(), line.size(), 2.0f, color, false);
  // Which way it goes.
  const PhSplinePlace3d middle = now->at(now->length() * 0.5f);
  const float pixel = context.worldPerPixel(middle.position);
  for (const float side : {1.0f, -1.0f})
    context.batch.addLine(middle.position + middle.front * (6.0f * pixel),
                          middle.position - middle.front * (6.0f * pixel) +
                              middle.right * (side * 7.0f * pixel),
                          2.0f, color);
}

float PhSplineComponent3d::pick(const PhPickContext &context) const {
  if (!node())
    return -1.0f;
  const auto now = path();
  if (!now->isValid())
    return context.hitMarker(originOf(node()->worldMatrix()), kPointRadiusPx);
  // A click on a point is the point's.
  for (const PhNode3d *point : points())
    if (context.hitMarker(originOf(point->worldMatrix()), kPointRadiusPx) >=
        0.0f)
      return -1.0f;
  const auto line = now->polyline();
  float nearest = kLineRadiusPx, along = -1.0f;
  for (size_t i = 0; i + 1 < line.size(); ++i) {
    const auto from = onScreen(context, line[i]);
    const auto to = onScreen(context, line[i + 1]);
    if (!from || !to)
      continue;
    const PhVector2f way = *to - *from;
    const float length = way.squaredNorm();
    const float share =
        length > 0.0f
            ? std::clamp((context.cursor - *from).dot(way) / length, 0.0f, 1.0f)
            : 0.0f;
    const float off = (context.cursor - (*from + way * share)).norm();
    const PhVector3f at = line[i] * (1.0f - share) + line[i + 1] * share;
    const float t = (at - context.rayOrigin).dot(context.rayDirection);
    if (off < nearest && t >= 0.0f) {
      nearest = off;
      along = t;
    }
  }
  return along;
}

bool PhSplineComponent3d::pickRect(const PhRectPickContext &context) const {
  if (!node())
    return false;
  const auto now = path();
  if (!now->isValid())
    return context.containsPoint(originOf(node()->worldMatrix()));
  const auto line = now->polyline();
  for (size_t i = 0; i + 1 < line.size(); ++i)
    if (context.overlaps(std::span(line).subspan(i, 2)))
      return true;
  return false;
}

PH_REGISTRATION {
  using Point = PhSplinePointComponent3d;
  PhType<Point>("SplinePointComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Spline Point")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::ComponentCommands, "AddSplinePointCommand")
      .typeMeta(PhMeta::Description,
                "A point of the Spline its node is right under. The node's +Y "
                "is up for what is on the spline there, and its scale how "
                "large.")
      .property("corner", &Point::isCorner, &Point::setCorner)
      .meta(PhMeta::Description,
            "The line turns here at once rather than going round.");

  using Spline = PhSplineComponent3d;
  PhType<Spline>("SplineComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Spline")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::ComponentCommands, "AddSplinePointCommand")
      .typeMeta(PhMeta::Description,
                "A smooth line through the Spline Points right under it, in "
                "their order: for a node to go along (Follow Spline), for "
                "copies to stand on (Mesh Copies) or to be drawn as a tube "
                "(Tube).")
      .property("closed", &Spline::isClosed, &Spline::setClosed)
      .meta(PhMeta::Description, "It goes back to its first point.")
      .property("upright", &Spline::isUpright, &Spline::setUpright)
      .meta(PhMeta::Description,
            "What is on it keeps to its points' up (+Y). Off, it turns only "
            "as the line does: over in a loop, and evenly where the line goes "
            "straight up.")
      .readOnlyProperty("length", &Spline::length)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How long it is, in the world.")
      .readOnlyProperty("status", &Spline::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "What is missing, or how long it is.");
}
