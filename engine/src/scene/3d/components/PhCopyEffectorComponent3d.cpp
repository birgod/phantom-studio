#include "scene/3d/components/PhCopyEffectorComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

namespace {

const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kMarkerRadiusPx = 16.0f;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

void collect(const PhNode3d &node, uint32_t mask,
             std::vector<PhMeshCopies::Effector> &found) {
  if (!node.isActive() || node.hasFlag(PhNodeFlag::EditorOnly))
    return;
  for (const auto *each : node.getComponents<PhCopyEffectorComponent3d>())
    if (found.size() < PhMeshCopies::MaxEffectors && (each->group() & mask) &&
        each->isEnabled() && !each->hasFlag(PhComponentFlag::EditorOnly))
      if (auto placed = each->placed())
        found.push_back(*placed);
  for (size_t i = 0; i < node.childCount(); ++i)
    collect(*node.getChild(i), mask, found);
}

// One of the settings, read and written as a property.
template <auto Member> auto read() {
  return [](const PhCopyEffectorComponent3d &component) {
    return component.effector().*Member;
  };
}
template <auto Member> auto write(const char *property) {
  return [property](PhCopyEffectorComponent3d &component, const auto &value) {
    component.change(Member, value, property);
  };
}
// The same, not below `Least`.
template <auto Member> auto writeFrom(const char *property, float least) {
  return [property, least](PhCopyEffectorComponent3d &component, float value) {
    component.change(Member, std::max(value, least), property);
  };
}
template <auto Member> auto writeShare(const char *property) {
  return [property](PhCopyEffectorComponent3d &component, float value) {
    component.change(Member, std::clamp(value, 0.0f, 1.0f), property);
  };
}

} // namespace

PhCopyEffectorComponent3d::PhCopyEffectorComponent3d() = default;
PhCopyEffectorComponent3d::~PhCopyEffectorComponent3d() = default;

void PhCopyEffectorComponent3d::setRadius(float radius) {
  radius = std::max(radius, 0.0f);
  if (_radius == radius)
    return;
  _radius = radius;
  notifyPropertyChanged("radius");
}

void PhCopyEffectorComponent3d::setBoxSize(const PhVector3f &size) {
  const PhVector3f kept(std::max(size.x(), 0.0f), std::max(size.y(), 0.0f),
                        std::max(size.z(), 0.0f));
  if (_boxSize == kept)
    return;
  _boxSize = kept;
  notifyPropertyChanged("boxSize");
}

void PhCopyEffectorComponent3d::setGroup(uint32_t group) {
  if (_group == group)
    return;
  _group = group;
  notifyPropertyChanged("group");
}

std::optional<PhMeshCopies::Effector>
PhCopyEffectorComponent3d::placed() const {
  const PhMatrix4f world =
      node() ? node()->worldMatrix() : PhMatrix4f::Identity();
  if (!_effector.isFinite() || !world.toEigen().allFinite() ||
      world.toEigen().topLeftCorner<3, 3>().determinant() == 0.0f)
    return std::nullopt;
  PhMeshCopies::Effector placed;
  placed.effector = _effector;
  PhTransformf frame(world);
  const PhVector3f half = _effector.area == PhCopyEffectorArea::Box
                              ? PhVector3f(_boxSize * 0.5f)
                              : PhVector3f(_radius, _radius, _radius);
  placed.halfSize = half.cwiseProduct(PhVector3f(frame.scale().cwiseAbs()));
  if (!placed.halfSize.toEigen().allFinite())
    return std::nullopt;
  frame.setScale({1.0f, 1.0f, 1.0f});
  placed.matrix = frame.toMatrix();
  if (const PhScene *scene = node() ? node()->scene() : nullptr;
      scene && _effector.isMoving())
    placed.time = scene->contentTime();
  return placed;
}

std::vector<PhMeshCopies::Effector>
PhCopyEffectorComponent3d::reaching(const PhNode3d &node, uint32_t mask) {
  std::vector<PhMeshCopies::Effector> found;
  const PhNode3d *root = &node;
  while (const PhNode3d *parent = root->parent())
    root = parent;
  if (mask)
    collect(*root, mask, found);
  return found;
}

void PhCopyEffectorComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  const auto shown = placed();
  if (!node() || !shown)
    return;
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;
  const PhVector3f origin = originOf(shown->matrix);
  const float pixel = context.worldPerPixel(origin);

  // Three little squares in a row, the middle one lifted out of it.
  for (int i = -1; i <= 1; ++i) {
    const PhVector3f at =
        origin + context.cameraRight * (float(i) * 11.0f * pixel) +
        context.cameraUp * ((i == 0 ? 7.0f : -4.0f) * pixel);
    context.batch.addPoint(at, i == 0 ? 9.0f : 7.0f, color);
  }
  if (!context.selected)
    return;

  const PhShapeOutline3d outline{context.batch, shown->matrix, color};
  const PhVector3f x = PhVector3f::UnitX(), y = PhVector3f::UnitY(),
                   z = PhVector3f::UnitZ();
  const PhVector3f &half = shown->halfSize;
  if (_effector.area == PhCopyEffectorArea::Sphere) {
    outline.ellipse(PhVector3f::Zero(), x * half.x(), y * half.y());
    outline.ellipse(PhVector3f::Zero(), y * half.y(), z * half.z());
    outline.ellipse(PhVector3f::Zero(), z * half.z(), x * half.x());
  } else if (_effector.area == PhCopyEffectorArea::Box) {
    outline.box(half * 2.0f);
  }
  // How far it moves them, or which way a wave goes.
  if (_effector.drives())
    outline.line(PhVector3f::Zero(), _effector.offset * _effector.strength);
  if (_effector.kind == PhCopyEffectorKind::Wave && !_effector.rings) {
    const PhVector3f tip = z * (60.0f * pixel);
    outline.line(PhVector3f::Zero(), tip);
    for (const PhVector3f &side : {x, PhVector3f(-x)})
      outline.line(tip, tip * 0.75f + side * (7.0f * pixel));
  }
}

float PhCopyEffectorComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(originOf(node()->worldMatrix()),
                                    kMarkerRadiusPx)
                : -1.0f;
}

bool PhCopyEffectorComponent3d::pickRect(
    const PhRectPickContext &context) const {
  return node() && context.containsPoint(originOf(node()->worldMatrix()));
}

PH_REGISTRATION {
  using C = PhCopyEffectorComponent3d;
  using E = PhCopyEffector;
  using Kind = PhCopyEffectorKind;
  using Area = PhCopyEffectorArea;
  PhType<C>("CopyEffectorComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Copy Effector")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::Description,
                "Works on the copies of Mesh Copies that are near it: moves, "
                "turns, sizes and colours them, all alike, at random, by noise "
                "or in waves, turns them to it, or hides them.")
      .property("kind", read<&E::kind>(), write<&E::kind>("kind"))
      .meta(PhMeta::Description,
            "Move: all alike. Random: each its own, up to as far either way. "
            "Noise: those near one another nearly alike. Wave: to and fro. "
            "Aim: turns their front (+Z) to its middle. Hide: shrinks them to "
            "nothing.")
      .property("area", read<&E::area>(), write<&E::area>("area"))
      .meta(PhMeta::Description, "Where it works.")
      .property("radius", &C::radius, &C::setRadius)
      .meta(PhMeta::EditorVisibleWhen, "area")
      .meta(PhMeta::EditorVisibleEquals, Area::Sphere)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The sphere's.")
      .property("boxSize", &C::boxSize, &C::setBoxSize)
      .meta(PhMeta::EditorVisibleWhen, "area")
      .meta(PhMeta::EditorVisibleEquals, Area::Box)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The box's, from side to side.")
      .property("falloff", read<&E::falloff>(),
                writeShare<&E::falloff>("falloff"))
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How softly it begins at the edge of its area: 0 all at once, 1 "
            "growing all the way to the middle.")
      .property("outside", read<&E::outside>(), write<&E::outside>("outside"))
      .meta(PhMeta::Description, "Works all round its area in place of in it.")
      .property("strength", read<&E::strength>(),
                write<&E::strength>("strength"))
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much of it is done: 0 nothing, 1 all of it. Below 0 it is "
            "done the other way round: Aim turns them away.")
      .readOnlyProperty("isDriving",
                        [](const C &c) { return c.effector().drives(); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("offset", read<&E::offset>(), write<&E::offset>("offset"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far it moves them, along the effector's own axes.")
      .property("rotation", read<&E::rotation>(),
                write<&E::rotation>("rotation"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::Description,
            "How far it turns each, round the copy's own axes.")
      .property("scale", read<&E::scale>(), write<&E::scale>("scale"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How many times as large it makes them along their own axes; 1 "
            "leaves them as they are.")
      .property("colorAmount", read<&E::colorAmount>(),
                writeShare<&E::colorAmount>("colorAmount"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How much of the effector's colour they take in place of their "
            "own.")
      .property("color", read<&E::color>(), write<&E::color>("color"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Description, "The colour they take.")
      .readOnlyProperty("isFlowing",
                        [](const C &c) {
                          return c.effector().kind == Kind::Noise ||
                                 c.effector().kind == Kind::Wave;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("size", read<&E::size>(), writeFrom<&E::size>("size", 1e-3f))
      .meta(PhMeta::EditorVisibleWhen, "isFlowing")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How large the noise is, or a wave from crest to crest.")
      .property("speed", read<&E::speed>(), write<&E::speed>("speed"))
      .meta(PhMeta::EditorVisibleWhen, "isFlowing")
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast the noise changes, or how many waves go by a second; 0 "
            "holds them still.")
      .property("rings", read<&E::rings>(), write<&E::rings>("rings"))
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Wave)
      .meta(PhMeta::Description,
            "The waves go out from its middle. Off, along its front (+Z).")
      .readOnlyProperty("isSeeded",
                        [](const C &c) {
                          return c.effector().kind == Kind::Random ||
                                 c.effector().kind == Kind::Noise;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("seed", read<&E::seed>(), write<&E::seed>("seed"))
      .meta(PhMeta::EditorVisibleWhen, "isSeeded")
      .meta(PhMeta::Description,
            "What its randomness follows from: the same seed is the same "
            "every time.")
      .property("group", &C::group, &C::setGroup)
      .meta(PhMeta::Description,
            "Which copies it works on, a bit each: those with one of these in "
            "their Effector Mask.");
}
