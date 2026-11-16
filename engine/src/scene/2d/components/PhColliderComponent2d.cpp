#include "scene/2d/components/PhColliderComponent2d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/2d/PhNode2d.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;

PhVector2f apply(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}

// How much `m` scales a length: the mean of its two axes' scales.
float lengthScale(const PhMatrix4f &m) {
  return std::sqrt(std::fabs(m(0, 0) * m(1, 1) - m(0, 1) * m(1, 0)));
}

// Round outlines as polylines: a full circle, or a capsule's two halves.
void arc(std::vector<PhVector2f> &out, PhVector2f centre, float radius,
         float from, float to, int segments) {
  for (int i = 0; i <= segments; ++i) {
    const float a = from + (to - from) * static_cast<float>(i) / segments;
    out.emplace_back(centre.x() + radius * std::cos(a),
                     centre.y() + radius * std::sin(a));
  }
}

} // namespace

struct PhColliderComponent2d::Impl {
  PhShape2dType shape = PhShape2dType::Box;
  PhVector2f size{1.0f, 1.0f};
  float radius = 0.5f;
  float length = 1.0f;
  std::vector<PhVector2f> points{{-0.5f, -0.5f}, {0.5f, -0.5f}, {0.0f, 0.5f}};
  PhVector2f offset{0.0f, 0.0f};
  float angle = 0.0f;
  float density = 1.0f;
  float friction = 0.6f;
  float restitution = 0.0f;
  bool sensor = false;
  uint32_t layer = 1;
  uint32_t mask = 0xffffffffu;

  PhMatrix4f local() const {
    PhMatrix4f m = PhMatrix4f::Identity();
    const float c = std::cos(angle * kRadians), s = std::sin(angle * kRadians);
    m(0, 0) = c;
    m(0, 1) = -s;
    m(1, 0) = s;
    m(1, 1) = c;
    m(0, 3) = offset.x();
    m(1, 3) = offset.y();
    return m;
  }
};

PhColliderComponent2d::PhColliderComponent2d()
    : _impl(std::make_unique<Impl>()) {}
PhColliderComponent2d::~PhColliderComponent2d() = default;

#define PH_COLLIDER_SETTING(Type, Getter, Setter, member, name, ...)           \
  Type PhColliderComponent2d::Getter() const { return _impl->member; }         \
  void PhColliderComponent2d::Setter(Type value) {                             \
    __VA_ARGS__;                                                               \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    authored(name);                                                            \
  }

PH_COLLIDER_SETTING(PhShape2dType, getShape, setShape, shape, "shape", )
PH_COLLIDER_SETTING(float, getRadius, setRadius, radius, "radius",
                    value = std::max(value, 0.0f))
PH_COLLIDER_SETTING(float, getLength, setLength, length, "length",
                    value = std::max(value, 0.0f))
PH_COLLIDER_SETTING(float, getAngle, setAngle, angle, "angle", )
PH_COLLIDER_SETTING(float, getDensity, setDensity, density, "density",
                    value = std::max(value, 0.0f))
PH_COLLIDER_SETTING(float, getFriction, setFriction, friction, "friction",
                    value = std::max(value, 0.0f))
PH_COLLIDER_SETTING(float, getRestitution, setRestitution, restitution,
                    "restitution", value = std::max(value, 0.0f))
PH_COLLIDER_SETTING(bool, isSensor, setSensor, sensor, "sensor", )
PH_COLLIDER_SETTING(uint32_t, getLayer, setLayer, layer, "layer", )
PH_COLLIDER_SETTING(uint32_t, getMask, setMask, mask, "mask", )
#undef PH_COLLIDER_SETTING

PhVector2f PhColliderComponent2d::getSize() const { return _impl->size; }
void PhColliderComponent2d::setSize(const PhVector2f &size) {
  const PhVector2f clamped(std::max(size.x(), 0.0f), std::max(size.y(), 0.0f));
  if (_impl->size == clamped)
    return;
  _impl->size = clamped;
  authored("size");
}

const std::vector<PhVector2f> &PhColliderComponent2d::getPoints() const {
  return _impl->points;
}
void PhColliderComponent2d::setPoints(std::vector<PhVector2f> points) {
  if (_impl->points == points)
    return;
  _impl->points = std::move(points);
  authored("points");
}

PhVector2f PhColliderComponent2d::getOffset() const { return _impl->offset; }
void PhColliderComponent2d::setOffset(const PhVector2f &offset) {
  if (_impl->offset == offset)
    return;
  _impl->offset = offset;
  authored("offset");
}

std::vector<PhVector2f> PhColliderComponent2d::outline() const {
  const auto &im = *_impl;
  std::vector<PhVector2f> local;
  switch (im.shape) {
  case PhShape2dType::Box: {
    const float hx = im.size.x() * 0.5f, hy = im.size.y() * 0.5f;
    local = {{-hx, -hy}, {hx, -hy}, {hx, hy}, {-hx, hy}};
    break;
  }
  case PhShape2dType::Circle:
    arc(local, {0.0f, 0.0f}, im.radius, 0.0f, 2.0f * std::numbers::pi_v<float>,
        32);
    break;
  case PhShape2dType::Capsule: {
    const float h = im.length * 0.5f, pi = std::numbers::pi_v<float>;
    arc(local, {h, 0.0f}, im.radius, -pi * 0.5f, pi * 0.5f, 12);
    arc(local, {-h, 0.0f}, im.radius, pi * 0.5f, pi * 1.5f, 12);
    break;
  }
  case PhShape2dType::Polygon:
    local = im.points;
    break;
  }
  const PhMatrix4f m = im.local();
  for (auto &p : local)
    p = apply(m, p);
  return local;
}

PhPhysics2dShape
PhColliderComponent2d::describe(const PhMatrix4f &toBody) const {
  const auto &im = *_impl;
  const PhMatrix4f m = toBody * im.local();
  const float scale = lengthScale(m);
  PhPhysics2dShape shape;
  shape.id = getId();
  shape.type = im.shape;
  shape.radius = im.radius * scale;
  switch (im.shape) {
  case PhShape2dType::Box: {
    const float hx = im.size.x() * 0.5f, hy = im.size.y() * 0.5f;
    for (const PhVector2f p : {PhVector2f(-hx, -hy), PhVector2f(hx, -hy),
                               PhVector2f(hx, hy), PhVector2f(-hx, hy)})
      shape.points.push_back(apply(m, p));
    shape.radius = 0.0f;
    break;
  }
  case PhShape2dType::Circle:
    shape.center = apply(m, {0.0f, 0.0f});
    break;
  case PhShape2dType::Capsule:
    shape.point0 = apply(m, {-im.length * 0.5f, 0.0f});
    shape.point1 = apply(m, {im.length * 0.5f, 0.0f});
    break;
  case PhShape2dType::Polygon:
    for (const auto &p : im.points)
      shape.points.push_back(apply(m, p));
    shape.radius = 0.0f;
    break;
  }
  shape.density = im.density;
  shape.friction = im.friction;
  shape.restitution = im.restitution;
  shape.sensor = im.sensor;
  shape.layer = im.layer;
  shape.mask = im.mask;
  return shape;
}

std::optional<PhRectf> PhColliderComponent2d::localBounds() const {
  const auto points = outline();
  if (points.empty())
    return std::nullopt;
  PhRectf bounds(points.front(), PhVector2f(0.0f, 0.0f));
  for (const auto &p : points)
    bounds.expand(p);
  return bounds;
}

void PhColliderComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  auto *node = getNode();
  if (!node)
    return;
  const PhMatrix4f world = node->getWorldMatrix();
  auto points = outline();
  if (points.size() < 2)
    return;
  std::vector<PhVector3f> line;
  line.reserve(points.size() + 1);
  for (const auto &p : points) {
    const PhVector2f w = apply(world, p);
    line.emplace_back(w.x(), w.y(), 0.0f);
  }
  line.push_back(line.front());
  // Green, a sensor yellow; brighter when selected.
  const float a = context.selected ? 1.0f : 0.7f;
  const PhColor color = _impl->sensor ? PhColor(1.0f, 0.85f, 0.2f, a)
                                      : PhColor(0.35f, 0.95f, 0.45f, a);
  context.batch.addPolyline(line.data(), line.size(),
                            context.selected ? 2.0f : 1.5f, color);
}

PH_REGISTRATION {
  PhType<PhColliderComponent2d>("ColliderComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhPhysicsComponent2d>()
      .type_meta(PhMeta::NodePreset, "Collider")
      .type_meta(PhMeta::PresetCategory, "2D Physics")
      .type_meta(PhMeta::Description,
                 "A shape the 2D physics sees: part of the body on its node or "
                 "above it, or of the world when there is none")
      .begin_enum<PhShape2dType>("Shape2dType")
      .value("Circle", PhShape2dType::Circle)
      .value("Box", PhShape2dType::Box)
      .value("Capsule", PhShape2dType::Capsule)
      .value("Polygon", PhShape2dType::Polygon)
      .end_enum()
      .property(
          "shape",
          [](const PhColliderComponent2d &c) {
            return static_cast<int>(c.getShape());
          },
          [](PhColliderComponent2d &c, int v) {
            c.setShape(static_cast<PhShape2dType>(v));
          })
      .meta(PhMeta::Enum, "Shape2dType")
      .readonly_property("hasRadius",
                         [](const PhColliderComponent2d &c) {
                           return c.getShape() == PhShape2dType::Circle ||
                                  c.getShape() == PhShape2dType::Capsule;
                         })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .property("size", &PhColliderComponent2d::getSize,
                &PhColliderComponent2d::setSize)
      .meta(PhMeta::Description, "The box's width and height")
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals, static_cast<int>(PhShape2dType::Box))
      .property("radius", &PhColliderComponent2d::getRadius,
                &PhColliderComponent2d::setRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "The circle's, and the capsule's ends'")
      .meta(PhMeta::EditorVisibleWhen, "hasRadius")
      .property("length", &PhColliderComponent2d::getLength,
                &PhColliderComponent2d::setLength)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Between the centres of the capsule's round ends, along its x")
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhShape2dType::Capsule))
      .property("points", &PhColliderComponent2d::getPoints,
                &PhColliderComponent2d::setPoints)
      .meta(PhMeta::Description,
            "The polygon's corners, convex; more than 8 are hulled")
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhShape2dType::Polygon))
      .property("offset", &PhColliderComponent2d::getOffset,
                &PhColliderComponent2d::setOffset)
      .property("angle", &PhColliderComponent2d::getAngle,
                &PhColliderComponent2d::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Degrees, counter-clockwise")
      .property("density", &PhColliderComponent2d::getDensity,
                &PhColliderComponent2d::setDensity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "Mass per square world unit")
      .property("friction", &PhColliderComponent2d::getFriction,
                &PhColliderComponent2d::setFriction)
      .meta(PhMeta::Min, 0.0)
      .property("restitution", &PhColliderComponent2d::getRestitution,
                &PhColliderComponent2d::setRestitution)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "Bounce: 0 stops, 1 keeps all its speed")
      .property("sensor", &PhColliderComponent2d::isSensor,
                &PhColliderComponent2d::setSensor)
      .meta(PhMeta::Description,
            "Feels what enters it (onSensorEnter / onSensorExit) and pushes "
            "nothing")
      .property("layer", &PhColliderComponent2d::getLayer,
                &PhColliderComponent2d::setLayer)
      .meta(PhMeta::Description, "What it is: category bits")
      .property("mask", &PhColliderComponent2d::getMask,
                &PhColliderComponent2d::setMask)
      .meta(PhMeta::Description,
            "What it touches: the layers it collides with");
}
