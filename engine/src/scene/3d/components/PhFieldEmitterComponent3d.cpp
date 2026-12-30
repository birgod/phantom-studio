#include "scene/3d/components/PhFieldEmitterComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhDistanceField.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/3d/PhShownPoints3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhParticleComponent3d.hpp"
#include "scene/3d/components/PhSolidComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <Eigen/Dense>

namespace {

const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kMarkerRadiusPx = 16.0f;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

// Of a colour as it is chosen, a display's signal.
PhColor linearOf(const PhColor &color) {
  const auto light = [](float signal) {
    return std::pow(std::max(signal, 0.0f), 2.2f);
  };
  return {light(color.r), light(color.g), light(color.b), color.a};
}

} // namespace

PhFieldEmitterComponent3d::PhFieldEmitterComponent3d() = default;
PhFieldEmitterComponent3d::~PhFieldEmitterComponent3d() = default;

template <typename T>
void PhFieldEmitterComponent3d::change(T &held, const T &value,
                                       const char *property) {
  if (held == value)
    return;
  held = value;
  notifyPropertyChanged(property);
}

void PhFieldEmitterComponent3d::setShape(PhFieldEmitterShape shape) {
  change(_shape, shape, "shape");
}
void PhFieldEmitterComponent3d::setRadius(float radius) {
  change(_radius, std::max(radius, 0.0f), "radius");
}
void PhFieldEmitterComponent3d::setBoxSize(const PhVector3f &size) {
  change(_boxSize, PhVector3f(size.toEigen().cwiseMax(0.0f)), "boxSize");
}
void PhFieldEmitterComponent3d::setSoftness(float softness) {
  change(_softness, std::clamp(softness, 0.0f, 1.0f), "softness");
}
void PhFieldEmitterComponent3d::setSource(PhRef<PhNode3d> source) {
  if (_source.get() == source.get())
    return;
  _source = std::move(source);
  notifyPropertyChanged("source");
}
void PhFieldEmitterComponent3d::setReach(float metres) {
  change(_reach, std::max(metres, 0.0f), "reach");
}
void PhFieldEmitterComponent3d::setFollow(float part) {
  change(_follow, part, "follow");
}
void PhFieldEmitterComponent3d::setOutward(float speed) {
  change(_outward, speed, "outward");
}
void PhFieldEmitterComponent3d::setDensity(float density) {
  change(_density, std::max(density, 0.0f), "density");
}
void PhFieldEmitterComponent3d::setColor(const PhColor &color) {
  change(_color, color, "color");
}
void PhFieldEmitterComponent3d::setHeat(float heat) {
  change(_heat, heat, "heat");
}
void PhFieldEmitterComponent3d::setVelocity(const PhVector3f &velocity) {
  change(_velocity, velocity, "velocity");
}
void PhFieldEmitterComponent3d::setGrip(float grip) {
  change(_grip, std::max(grip, 0.0f), "grip");
}
void PhFieldEmitterComponent3d::setGroup(uint32_t group) {
  change(_group, group, "group");
}

PhFieldEmitterComponent3d::Placed PhFieldEmitterComponent3d::placed() const {
  PhTransformf frame(node() ? node()->worldMatrix() : PhMatrix4f::Identity());
  const PhVector3f half = _shape == PhFieldEmitterShape::Box
                              ? PhVector3f(_boxSize * 0.5f)
                              : PhVector3f(_radius, _radius, _radius);
  Placed placed;
  placed.halfSize = half.cwiseProduct(PhVector3f(frame.scale().cwiseAbs()));
  frame.setScale({1.0f, 1.0f, 1.0f});
  placed.matrix = frame.toMatrix();
  return placed;
}

bool PhFieldEmitterComponent3d::scatter(PhNode3d &shown,
                                        const PhMatrix4f &toBox,
                                        PhVolumeSolver::Source &source) {
  using Shape = PhVolumeSolver::Source::Shape;
  // How large a metre of the space that `matrix` takes to the box is there.
  const auto scaleOf = [](const PhMatrix4f &matrix) {
    return std::cbrt(
        std::abs(matrix.toEigen().topLeftCorner<3, 3>().determinant()));
  };
  _mesh = {};
  _points.reset();
  const float metre = scaleOf(toBox);
  source.reach = _reach * metre;
  if (auto *particles = shown.getComponent<PhParticleComponent3d>()) {
    const auto points = particles->points();
    source.shape = Shape::Points;
    source.points = points.buffer;
    source.count = points.count;
    source.layout = PhPointLayout::Full;
    source.along = _follow;
    source.matrix = toBox * particles->modelMatrix();
  } else if (auto *mesh = shown.getComponent<PhMeshComponent3d>()) {
    // As a particle emitter has it: the areas are those at rest, where the
    // same vertices are bent, and else those of what is drawn.
    auto *drawn = mesh->renderMesh();
    auto *rest = mesh->mesh().get();
    if (!drawn)
      return false;
    _mesh = drawn->view();
    if (!rest || rest->vertexCount() != drawn->vertexCount())
      rest = drawn;
    if (!_mesh || !_surface.update(rest->mesh()))
      return false;
    source.shape = Shape::Surface;
    source.matrix = toBox * shown.worldMatrix();
    source.vertices = _mesh.vertexBuffer();
    source.vertexLayout = _mesh.vertexLayout();
    source.triangles = _surface.buffer();
    source.count = _surface.triangleCount();
    const float scale = scaleOf(source.matrix);
    source.area = _surface.area() * scale * scale;
    source.along = _outward * metre;
  } else if (const auto *solid = shown.getComponent<PhSolidComponent3d>()) {
    const auto measured = solid->measured();
    if (measured.field != _field) {
      _field = measured.field;
      _deepest = _field ? -std::ranges::min(_field->values) : 0.0f;
    }
    // There may be no inside to it.
    if (_deepest <= 0.0f)
      return false;
    source.shape = Shape::Field;
    source.field = _field;
    source.halfSize = {_deepest, _deepest, _deepest};
    source.matrix = toBox * measured.frame;
    source.along = _outward * metre;
    return true;
  } else {
    const auto [cloud, toWorld] = PhShownPoints3d::of(shown);
    if (!cloud)
      return false;
    const auto draw = cloud->takeDraw();
    _points = draw.buffer;
    source.shape = Shape::Points;
    source.points = _points.get();
    source.count = draw.count;
    source.layout = draw.layout;
    source.along = _follow;
    source.matrix = toBox * toWorld;
  }
  return source.count > 0;
}

std::optional<PhVolumeSolver::Source>
PhFieldEmitterComponent3d::in(const PhMatrix4f &field, const PhVector3f &size) {
  const Placed here = placed();
  const Eigen::Matrix4f toBox = field.toEigen().inverse();
  if (!toBox.allFinite())
    return std::nullopt;
  const Eigen::Matrix4f matrix = toBox * here.matrix.toEigen();
  PhNode3d *const shown = _source.get();
  // By the box round it in the field's own directions.
  const Eigen::Vector3f reach =
      matrix.topLeftCorner<3, 3>().cwiseAbs() * here.halfSize.toEigen();
  for (int axis = 0; axis < 3; ++axis)
    if (!shown &&
        !(std::abs(matrix(axis, 3)) - reach[axis] < size[axis] * 0.5f))
      return std::nullopt;

  using Source = PhVolumeSolver::Source;
  Source source;
  source.shape = _shape == PhFieldEmitterShape::Box ? Source::Shape::Box
                                                    : Source::Shape::Ellipsoid;
  source.halfSize = here.halfSize;
  source.matrix = PhMatrix4f(matrix);
  source.softness = _softness;
  source.density = _density;
  source.color = linearOf(_color);
  source.heat = _heat;
  source.velocity = PhVector3f(
      Eigen::Vector3f(matrix.topLeftCorner<3, 3>() * _velocity.toEigen()));
  source.grip = _grip;
  if (shown && (!shown->isActiveInHierarchy() ||
                !scatter(*shown, PhMatrix4f(toBox), source)))
    return std::nullopt;
  return source;
}

void PhFieldEmitterComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;
  const Placed shown = placed();
  const PhVector3f origin = originOf(shown.matrix);
  const float pixel = context.worldPerPixel(origin);

  // Three puffs, one on another.
  const PhVector3f x = PhVector3f::UnitX(), y = PhVector3f::UnitY(),
                   z = PhVector3f::UnitZ();
  const PhMatrix4f world = PhMatrix4f::Identity();
  const PhShapeOutline3d puffs{context.batch, world, color};
  const PhVector3f &right = context.cameraRight, &up = context.cameraUp;
  puffs.circle(origin - up * (8.0f * pixel), right, up, 4.0f * pixel);
  puffs.circle(origin + right * (3.0f * pixel), right, up, 5.0f * pixel);
  puffs.circle(origin + up * (10.0f * pixel) - right * (2.0f * pixel), right,
               up, 6.0f * pixel);
  if (!context.selected || _source)
    return;

  const PhShapeOutline3d outline{context.batch, shown.matrix, color};
  const PhVector3f &half = shown.halfSize;
  if (_shape == PhFieldEmitterShape::Box) {
    outline.box(half * 2.0f);
  } else {
    outline.ellipse(PhVector3f::Zero(), x * half.x(), y * half.y());
    outline.ellipse(PhVector3f::Zero(), y * half.y(), z * half.z());
    outline.ellipse(PhVector3f::Zero(), z * half.z(), x * half.x());
  }
  // Where it blows, as far as that goes in a tenth of a second.
  if (_grip > 0.0f)
    outline.line(PhVector3f::Zero(), _velocity * 0.1f);
}

float PhFieldEmitterComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(originOf(node()->worldMatrix()),
                                    kMarkerRadiusPx)
                : -1.0f;
}

bool PhFieldEmitterComponent3d::pickRect(
    const PhRectPickContext &context) const {
  return node() && context.containsPoint(originOf(node()->worldMatrix()));
}

PH_REGISTRATION {
  using C = PhFieldEmitterComponent3d;
  PhEnum<PhFieldEmitterShape>("FieldEmitterShape")
      .module("Scene3d")
      .value("Sphere", PhFieldEmitterShape::Sphere)
      .value("Box", PhFieldEmitterShape::Box);

  PhType<C>("FieldEmitterComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Field Emitter")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Description,
                "Lets smoke and warmth into the Volume Fields it is in, or "
                "blows in them.")
      .property("shape", &C::shape, &C::setShape)
      .property("radius", &C::radius, &C::setRadius)
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals, PhFieldEmitterShape::Sphere)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The sphere's.")
      .property("boxSize", &C::boxSize, &C::setBoxSize)
      .meta(PhMeta::EditorVisibleWhen, "shape")
      .meta(PhMeta::EditorVisibleEquals, PhFieldEmitterShape::Box)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The box's, from side to side.")
      .property("softness", &C::softness, &C::setSoftness)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How softly its edge fades: 0 at once, 1 all the way from the "
            "middle.")
      .property("source", &C::source, &C::setSource)
      .meta(PhMeta::Description,
            "A node for smoke to come off in place of the shape: all over its "
            "mesh, round each of its particles, or of the points of its cloud "
            "or its sensor, or all through its Solid.")
      .property("reach", &C::reach, &C::setReach)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far from the Source smoke comes. A cell of the field at "
            "least, and three at most. A Solid has the Softness for it.")
      .property("follow", &C::follow, &C::setFollow)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How much of the Source's particles' own velocity the air takes "
            "up, with a Grip above 0.")
      .property("outward", &C::outward, &C::setOutward)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description,
            "How fast it blows out of the Source's mesh or Solid, with a Grip "
            "above 0.")
      .property("density", &C::density, &C::setDensity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How much smoke it lets in each second. 0 lets in none, and what "
            "is there goes on.")
      .property("color", &C::color, &C::setColor)
      .meta(PhMeta::Description, "The smoke's.")
      .property("heat", &C::heat, &C::setHeat)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How much warmer it makes the air each second: warm air rises. "
            "Below 0 it cools it, and it sinks.")
      .property("velocity", &C::velocity, &C::setVelocity)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description,
            "How fast, and which way of the node, it blows, with a Grip above "
            "0.")
      .property("grip", &C::grip, &C::setGrip)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Description,
            "How fast the air in it takes up its Velocity. 0 leaves the air "
            "alone.")
      .property("group", &C::group, &C::setGroup)
      .meta(PhMeta::Description,
            "Which fields it is for, a bit each: those with one of these in "
            "their Emitter Mask.");
}
