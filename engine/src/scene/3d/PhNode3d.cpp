#include "scene/3d/PhNode3d.hpp"

#include "core/PhObject.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <cmath>
#include <numbers>
#include <optional>
#include <string_view>

struct PhNode3d::Impl {
  PhTransformf transform;
  std::optional<PhTransformf> savedPose;
  int savedPoseHolds = 0;
  bool savedPoseHeld = false; // taken by the first hold
  PhVector3f eulerHint = PhVector3f::Zero();
  uint32_t layer = 0;
  bool destroyPending = false;
};

PhNode3d::PhNode3d() : PhNode3d("Node") {}

PhNode3d::PhNode3d(const std::string &name) : _impl(std::make_unique<Impl>()) {
  _impl->transform.setOnChangedCallback(
      [this]() { notifyPropertyChanged("transform"); });
  setName(name);
}

PhNode3d::~PhNode3d() {
  // Its components go after what is its own here, and one that still holds its
  // pose (PhPoseOverride3d) would let go of a node that is half gone.
  invalidateRefs();
  _impl->transform.setOnChangedCallback(nullptr);
  _impl->transform.setParent(nullptr);
  // The children's transforms hang from this one, which goes first.
  for (auto *child : children())
    child->_impl->transform.setParent(nullptr);
}

bool PhNode3d::acceptsComponent(const PhComponent &component) const {
  return dynamic_cast<const PhComponent3d *>(&component) != nullptr;
}

bool PhNode3d::acceptsChild(const PhSceneNode &child) const {
  return dynamic_cast<const PhNode3d *>(&child) != nullptr;
}

std::unique_ptr<PhSceneNode> PhNode3d::makeNode(const std::string &name) const {
  return std::make_unique<PhNode3d>(name);
}

void PhNode3d::moveKeepingPlace(PhSceneNode &parent, size_t index) {
  auto *to = dynamic_cast<PhNode3d *>(&parent);
  if (!to)
    return;
  const auto world = _impl->transform.worldMatrix();
  moveNodeTo(parent, index);
  _impl->transform.decompose(to->_impl->transform.worldMatrix().inverse() *
                             world);
}

std::shared_ptr<PhComponent>
PhNode3d::makeComponent(const std::string &typeName) const {
  auto made = phMakeNodeComponent(typeName);
  return made && acceptsComponent(*made) ? made : nullptr;
}

void PhNode3d::onParentChanged() {
  auto *outer = parent();
  _impl->transform.setParent(outer ? &outer->_impl->transform : nullptr);
}

PhTransformf &PhNode3d::transform() { return _impl->transform; }

const PhTransformf &PhNode3d::transform() const { return _impl->transform; }

const PhTransformf *PhNode3d::savedPose() const {
  return _impl->savedPose ? &*_impl->savedPose : nullptr;
}

void PhNode3d::setSavedPose(const PhTransformf &pose) {
  _impl->savedPose = pose;
}

void PhNode3d::clearSavedPose() { _impl->savedPose.reset(); }

void PhNode3d::holdSavedPose() {
  if (_impl->savedPoseHolds++ == 0 && !_impl->savedPose) {
    _impl->savedPose = _impl->transform;
    _impl->savedPoseHeld = true;
  }
}

void PhNode3d::dropSavedPose() {
  if (_impl->savedPoseHolds > 0 && --_impl->savedPoseHolds == 0 &&
      _impl->savedPoseHeld) {
    _impl->savedPose.reset();
    _impl->savedPoseHeld = false;
  }
}

void PhNode3d::writeSavedState(PhArchive &node,
                               const PhArchiveRefResolver &refs) const {
  const PhTransformf *pose = savedPose();
  if (!pose)
    return;
  PhNode3d posed;
  posed.transform() = *pose;
  PhArchive written = PhReflectionArchive::save(
      &posed, PhTypeRegistry::getType<PhNode3d>(), &refs);
  node["position"] = written["position"];
  node["rotation"] = written["rotation"];
}

PhNode3d *PhNode3d::createChild(const std::string &name) {
  return addChild(std::make_unique<PhNode3d>(name));
}

const PhVector3f &PhNode3d::eulerHint() const { return _impl->eulerHint; }

void PhNode3d::setEulerHint(const PhVector3f &degrees) {
  if (_impl->eulerHint == degrees)
    return;
  _impl->eulerHint = degrees;
  notifyPropertyChanged("eulerHint");
}

namespace {
constexpr float kRad2Deg = 180.0f / std::numbers::pi_v<float>;
constexpr float kDeg2Rad = std::numbers::pi_v<float> / 180.0f;
// How closely a rotation must match the hint for the hint to stand: well under
// what a float round trip through the scene loses, well over anything a user
// could see.
constexpr float kHintPrecision = 1e-4f;

PhQuaternionf rotationFromDegrees(const PhVector3f &angles) {
  return PhQuaternionf::fromEulerYXZ(angles * kDeg2Rad);
}

float nearestAngle(float angle, float reference) {
  return angle + std::round((reference - angle) / 360.0f) * 360.0f;
}

// The triple for `rotation` nearest `reference`: each angle within a turn of
// it, and of the two triples every rotation has, the closer.
PhVector3f degreesNearest(const PhQuaternionf &rotation,
                          const PhVector3f &reference) {
  const PhVector3f e = rotation.toEulerYXZ() * kRad2Deg;
  const PhVector3f base(nearestAngle(e.x(), reference.x()),
                        nearestAngle(e.y(), reference.y()),
                        nearestAngle(e.z(), reference.z()));
  // (x, y, z) and (180 - x, y + 180, z + 180) are the same rotation; x is the
  // middle angle of the YXZ order.
  const PhVector3f alternate(nearestAngle(180.0f - e.x(), reference.x()),
                             nearestAngle(e.y() + 180.0f, reference.y()),
                             nearestAngle(e.z() + 180.0f, reference.z()));
  return (alternate - reference).squaredNorm() <
                 (base - reference).squaredNorm()
             ? alternate
             : base;
}

float cleanZero(float value) { return std::abs(value) < 1e-5f ? 0.0f : value; }
} // namespace

PhVector3f PhNode3d::eulerAngles() const {
  const PhQuaternionf &rotation = _impl->transform.rotation();
  const PhVector3f &hint = _impl->eulerHint;
  // A node never typed into has a zero hint, and so shows the triple nearest
  // zero -- the plainest one.
  const PhVector3f shown =
      rotationFromDegrees(hint).isApprox(rotation, kHintPrecision)
          ? hint
          : degreesNearest(rotation, hint);
  return {cleanZero(shown.x()), cleanZero(shown.y()), cleanZero(shown.z())};
}

void PhNode3d::setEulerAngles(const PhVector3f &degrees) {
  _impl->transform.setRotation(rotationFromDegrees(degrees));
  setEulerHint(degrees);
}

bool PhNode3d::isTransformProperty(std::string_view name) {
  // "position.x" is the position.
  name = name.substr(0, name.find('.'));
  for (std::string_view transform :
       {"position", "rotation", "scale", "eulerHint", "eulerAngles"})
    if (name == transform)
      return true;
  return false;
}

void PhNode3d::setLayer(uint32_t layer) {
  if (_impl->layer == layer) {
    return;
  }
  _impl->layer = layer;
  onStateChanged();
  notifyPropertyChanged("layer");
}

uint32_t PhNode3d::layer() const { return _impl->layer; }

uint32_t PhNode3d::shownLayers() const {
  for (const PhNode3d *node = this; node; node = node->parent())
    if (const uint32_t own = node->layer())
      return own;
  return 1;
}

PhMatrix4f PhNode3d::worldMatrix() const {
  return _impl->transform.worldMatrix();
}

PhVector3f
PhNode3d::worldDirectionToParent(const PhVector3f &worldDirection) const {
  if (!parent())
    return worldDirection;

  const PhTransformf parent(this->parent()->worldMatrix());
  const PhVector3f rotated = parent.rotation().inverse() * worldDirection;
  const PhVector3f &scale = parent.scale();
  return {rotated.x() / (scale.x() != 0.0f ? scale.x() : 1.0f),
          rotated.y() / (scale.y() != 0.0f ? scale.y() : 1.0f),
          rotated.z() / (scale.z() != 0.0f ? scale.z() : 1.0f)};
}

void PhNode3d::destroyLater() {
  if (_impl->destroyPending) {
    return;
  }
  _impl->destroyPending = true;
  notifyPropertyChanged("destroyPending");
}

bool PhNode3d::isDestroyPending() const { return _impl->destroyPending; }

PH_REGISTRATION {
  PhType<PhNode3d>("Node3d")
      .module("Scene3d")
      .constructor<>()
      .constructor<const std::string &>()
      .base<PhSceneNode>()
      .scriptable()
      .typeMeta(PhMeta::ComponentBase, "Component3d")
      .typeMeta(PhMeta::TransformProperties, "position eulerAngles scale")
      .typeMeta(PhMeta::TellsChanges)
      .property(
          "position",
          [](const PhNode3d &n) { return n.transform().position(); },
          [](PhNode3d &n, const PhVector3f &v) {
            n.transform().setPosition(v);
          })
      .property(
          "rotation",
          [](const PhNode3d &n) { return n.transform().rotation(); },
          [](PhNode3d &n, const PhQuaternionf &v) {
            n.transform().setRotation(v);
          })
      .meta(PhMeta::Label, "Rotation (Quaternion)")
      .property(
          "scale", [](const PhNode3d &n) { return n.transform().scale(); },
          [](PhNode3d &n, const PhVector3f &v) { n.transform().setScale(v); })
      .property("eulerAngles", &PhNode3d::eulerAngles,
                &PhNode3d::setEulerAngles)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Transient)
      .meta(PhMeta::SavedAs, "rotation eulerHint")
      .meta(PhMeta::Label, "Rotation")
      .meta(PhMeta::Decimals, 2)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "The rotation in degrees, about Y, then X, then Z")
      .property("eulerHint", &PhNode3d::eulerHint, &PhNode3d::setEulerHint)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The Euler angles the rotation was last typed as, in degrees; "
            "which of its equivalent triples the editor shows. It turns "
            "nothing: eulerAngles does")
      .property(
          "layer",
          [](const PhNode3d &n) { return static_cast<int32_t>(n.layer()); },
          [](PhNode3d &n, int32_t v) { n.setLayer(static_cast<uint32_t>(v)); })
      .meta(PhMeta::Description,
            "Which layers it is in, a bit each: 1, 2, 4, 8 and so on, or a sum "
            "of them. A camera with none of them in its Culling Mask does not "
            "show it, and a light with none of them in its Affects does not "
            "reach it. 0 for those of the node it is under, or 1.")
      .readOnlyProperty("parent", &PhNode3d::parent)
      .readOnlyProperty("children", &PhNode3d::children)
      .readOnlyProperty("components", &PhNode3d::allComponents<>)
      .method("createChild", &PhNode3d::createChild)
      .params({"name"})
      .defaults({"Node"})
      .method("findByPath", &PhNode3d::findByPath)
      .params({"path"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The node below this one named by child names joined by '/' "
            "(\"Armature/Hips\"); empty is this node.")
      .method("getChild", &PhNode3d::getChild)
      .params({"index"})
      .method("findChild", &PhNode3d::findChild)
      .params({"name", "recursive"})
      .defaults({false})
      .method("getComponentShared", &PhNode3d::getComponentShared<>)
      .params({"index"})
      .method("createComponent", &PhNode3d::createComponent<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("createComponentWithProperties",
              &PhNode3d::createComponentWithProperties<>)
      .params({"typeName", "properties"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("findComponent", &PhNode3d::findComponent<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("findComponents", &PhNode3d::findComponents<>)
      .params({"typeName"})
      .method("findComponentInChildren", &PhNode3d::findComponentInChildren<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("findComponentInParent", &PhNode3d::findComponentInParent<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "Component3d")
      .method("allComponents", &PhNode3d::allComponents<>);
}
