#include "scene/composite/PhLayer.hpp"

#include "core/PhObject.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <algorithm>
#include <cmath>

#include <Eigen/Geometry>

struct PhLayer::Impl {
  PhVector2f position{0.0f, 0.0f};
  float rotation = 0.0f; // degrees
  PhVector2f scale{1.0f, 1.0f};
  PhVector2f size{100.0f, 100.0f};
  bool sizeAuthored = false;
  PhVector2f pivot{0.5f, 0.5f};
  float opacity = 1.0f;
};

PhLayer::PhLayer() : PhLayer("Layer") {}

PhLayer::PhLayer(const std::string &name) : _impl(std::make_unique<Impl>()) {
  setName(name);
}

PhLayer::~PhLayer() = default;

bool PhLayer::acceptsComponent(const PhNodeComponent &component) const {
  return dynamic_cast<const PhLayerComponent *>(&component) != nullptr;
}

std::unique_ptr<PhSceneNode> PhLayer::makeNode(const std::string &name) const {
  return std::make_unique<PhLayer>(name);
}

bool PhLayer::acceptsChild(const PhSceneNode &child) const {
  return dynamic_cast<const PhLayer *>(&child) != nullptr;
}

std::shared_ptr<PhNodeComponent>
PhLayer::makeComponent(const std::string &typeName) const {
  auto made = phMakeNodeComponent(typeName);
  return made && acceptsComponent(*made) ? made : nullptr;
}

void PhLayer::onParentChanged() { applyPreferredSize(); }

void PhLayer::onComponentAdded(PhNodeComponent &) { applyPreferredSize(); }

const PhVector2f &PhLayer::position() const { return _impl->position; }
void PhLayer::setPosition(const PhVector2f &pos) {
  if (fuzzyEqual(_impl->position.x(), pos.x()) &&
      fuzzyEqual(_impl->position.y(), pos.y()))
    return;
  _impl->position = pos;
  notifyPropertyChanged("position");
}
float PhLayer::rotation() const { return _impl->rotation; }
void PhLayer::setRotation(float deg) {
  if (fuzzyEqual(_impl->rotation, deg))
    return;
  _impl->rotation = deg;
  notifyPropertyChanged("rotation");
}
const PhVector2f &PhLayer::scale() const { return _impl->scale; }
void PhLayer::setScale(const PhVector2f &s) {
  if (fuzzyEqual(_impl->scale.x(), s.x()) &&
      fuzzyEqual(_impl->scale.y(), s.y()))
    return;
  _impl->scale = s;
  notifyPropertyChanged("scale");
}
const PhVector2f &PhLayer::size() const { return _impl->size; }
bool PhLayer::hasAuthoredSize() const { return _impl->sizeAuthored; }

void PhLayer::setSizeIfUnauthored(const PhVector2f &sz) {
  if (_impl->sizeAuthored || (fuzzyEqual(_impl->size.x(), sz.x()) &&
                              fuzzyEqual(_impl->size.y(), sz.y())))
    return;
  _impl->size = sz;
  notifyPropertyChanged("size");
}

void PhLayer::applyPreferredSize() {
  // A component may know what its node should be: a canvas is 1920x1080, an
  // output is whatever its device runs at, a layer fits its parent. It only
  // ever fills in a size nobody has chosen, so restoring a scene -- which sets
  // the size either side of this -- is unaffected.
  //
  // Asked again when the node is parented, because that is when a preference
  // that depends on the parent can first be answered: the editor builds a node
  // and fills it before putting it anywhere, so a layer added that way would
  // otherwise never learn what it was joining.
  if (_impl->sizeAuthored)
    return;
  for (auto *component : getAllComponents()) {
    if (!component)
      continue;
    const PhVector2f preferred = component->preferredLayerSize();
    if (preferred.x() > 0.0f && preferred.y() > 0.0f) {
      setSizeIfUnauthored(preferred);
      return;
    }
  }
}
void PhLayer::setSize(const PhVector2f &sz) {
  // Marked before the early-out: asking for the size it already has is still
  // choosing it, and a node saved at exactly the default would otherwise look
  // unchosen when it came back.
  _impl->sizeAuthored = true;
  if (fuzzyEqual(_impl->size.x(), sz.x()) &&
      fuzzyEqual(_impl->size.y(), sz.y()))
    return;
  _impl->size = sz;
  notifyPropertyChanged("size");
}
const PhVector2f &PhLayer::pivot() const { return _impl->pivot; }
void PhLayer::setPivot(const PhVector2f &p) {
  if (fuzzyEqual(_impl->pivot.x(), p.x()) &&
      fuzzyEqual(_impl->pivot.y(), p.y()))
    return;
  _impl->pivot = p;
  notifyPropertyChanged("pivot");
}
float PhLayer::opacity() const { return _impl->opacity; }
void PhLayer::setOpacity(float v) {
  v = std::clamp(v, 0.0f, 1.0f);
  if (fuzzyEqual(_impl->opacity, v))
    return;
  _impl->opacity = v;
  notifyPropertyChanged("opacity");
}
PhMatrix4f PhLayer::getWorldMatrix() const {
  float rad = deg2rad(_impl->rotation);
  Eigen::Affine3f local =
      Eigen::Translation3f(_impl->position.x(), _impl->position.y(), 0.0f) *
      Eigen::AngleAxisf(rad, Eigen::Vector3f::UnitZ()) *
      Eigen::Scaling(_impl->scale.x(), _impl->scale.y(), 1.0f);
  PhMatrix4f localMat(local.matrix());
  if (auto *parent = getParent())
    return parent->getWorldMatrix() * localMat;
  return localMat;
}

PhMatrix4f PhLayer::getRenderMatrix() const {
  Eigen::Affine3f geom =
      Eigen::Scaling(_impl->size.x(), _impl->size.y(), 1.0f) *
      Eigen::Translation3f(-_impl->pivot.x(), -_impl->pivot.y(), 0.0f);
  return getWorldMatrix() * PhMatrix4f(geom.matrix());
}

PhRectf PhLayer::localBounds() const {
  const auto &sz = _impl->size;
  const auto &piv = _impl->pivot;
  return PhRectf(-piv.x() * sz.x(), -piv.y() * sz.y(), sz.x(), sz.y());
}

PhRectf PhLayer::worldBounds() const {
  const PhRectf local = localBounds();
  const PhMatrix4f w = getWorldMatrix();
  auto xf = [&](float x, float y) -> PhVector2f {
    return {w(0, 0) * x + w(0, 1) * y + w(0, 3),
            w(1, 0) * x + w(1, 1) * y + w(1, 3)};
  };
  const PhVector2f tl = local.min(), br = local.max();
  PhRectf bounds(xf(tl.x(), tl.y()), PhVector2f(0.0f, 0.0f));
  bounds.expand(xf(br.x(), tl.y()));
  bounds.expand(xf(br.x(), br.y()));
  bounds.expand(xf(tl.x(), br.y()));
  return bounds;
}

bool PhLayer::containsPoint(const PhVector2f &canvasPos) const {
  PhMatrix4f inv = getWorldMatrix().inverse();
  PhVector2f local(
      inv(0, 0) * canvasPos.x() + inv(0, 1) * canvasPos.y() + inv(0, 3),
      inv(1, 0) * canvasPos.x() + inv(1, 1) * canvasPos.y() + inv(1, 3));
  return localBounds().contains(local);
}

PhLayer *PhLayer::createChild(const std::string &name) {
  return addChild(std::make_unique<PhLayer>(name));
}

void PhLayer::rewind() {
  for (auto *c : getAllComponents())
    c->onRewind();
  for (auto *child : getChildren())
    child->rewind();
}

bool PhLayer::isTransformProperty(std::string_view name) {
  // "position.x" is the position.
  name = name.substr(0, name.find('.'));
  for (std::string_view transform :
       {"position", "rotation", "scale", "size", "pivot", "opacity"})
    if (name == transform)
      return true;
  return false;
}

PH_REGISTRATION {
  PhType<PhLayer>("Layer")
      .module("SceneComposite")
      .constructor<>()
      .constructor<const std::string &>()
      .base_class<PhSceneNode>()
      .scriptable()
      .type_meta(PhMeta::ComponentBase, "LayerComponent")
      .type_meta(PhMeta::TransformProperties,
                 "position rotation scale size pivot opacity")
      .property(
          "position", [](const PhLayer &n) { return n.position(); },
          [](PhLayer &n, const PhVector2f &v) { n.setPosition(v); })
      .meta(PhMeta::Decimals, 1)
      .meta(PhMeta::Step, 1.0)
      .property(
          "rotation", [](const PhLayer &n) { return n.rotation(); },
          [](PhLayer &n, float v) { n.setRotation(v); })
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Decimals, 2)
      .meta(PhMeta::Step, 1.0)
      .property(
          "scale", [](const PhLayer &n) { return n.scale(); },
          [](PhLayer &n, const PhVector2f &v) { n.setScale(v); })
      .property(
          "size", [](const PhLayer &n) { return n.size(); },
          [](PhLayer &n, const PhVector2f &v) { n.setSize(v); })
      .meta(PhMeta::Decimals, 1)
      .meta(PhMeta::Step, 1.0)
      // A new layer's size is nobody's choice: going back to it would shrink
      // what the layer shows to a default square.
      .meta(PhMeta::KeptOnReset, true)
      .property(
          "pivot", [](const PhLayer &n) { return n.pivot(); },
          [](PhLayer &n, const PhVector2f &v) { n.setPivot(v); })
      .property(
          "opacity", [](const PhLayer &n) { return n.opacity(); },
          [](PhLayer &n, float v) { n.setOpacity(v); })
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .readonly_property("parent", &PhLayer::getParent)
      .readonly_property("children", &PhLayer::getChildren)
      .readonly_property("components", &PhLayer::getAllComponents<>)
      .method("createChild", &PhLayer::createChild)
      .params({"name"})
      .defaults({"Layer"})
      .method("getParent", &PhLayer::getParent)
      .method("getChildren", &PhLayer::getChildren)
      .method("getChild", &PhLayer::getChild)
      .params({"index"})
      .method("findChild", &PhLayer::findChild)
      .params({"name", "recursive"})
      .defaults({false})
      .method("getComponentShared", &PhLayer::getComponentShared<>)
      .params({"index"})
      .method("createComponent", &PhLayer::createComponent<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "LayerComponent")
      .method("createComponentWithProperties",
              &PhLayer::createComponentWithProperties<>)
      .params({"typeName", "properties"})
      .meta(PhMeta::ReturnsTypeNamedBy, "LayerComponent")
      .method("findComponent", &PhLayer::findComponent<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "LayerComponent")
      .method("findComponents", &PhLayer::findComponents<>)
      .params({"typeName"})
      .method("findComponentInChildren", &PhLayer::findComponentInChildren<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "LayerComponent")
      .method("findComponentInParent", &PhLayer::findComponentInParent<>)
      .params({"typeName"})
      .meta(PhMeta::ReturnsTypeNamedBy, "LayerComponent")
      .method("getAllComponents", &PhLayer::getAllComponents<>);
}
