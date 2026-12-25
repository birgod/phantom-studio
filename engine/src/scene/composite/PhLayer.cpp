#include "scene/composite/PhLayer.hpp"

#include "core/PhObject.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "serialization/PhReflectionArchive.hpp"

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

  // By a layout; and what is shown with it, the layer's own without.
  std::optional<PhLayerPlacement> placement;
  PhVector2f shownPosition = position;
  PhVector2f shownSize = size;

  void show() {
    shownPosition = placement ? placement->position : position;
    shownSize = placement ? PhVector2f{placement->width.value_or(size.x()),
                                       placement->height.value_or(size.y())}
                          : size;
  }
};

PhLayer::PhLayer() : PhLayer("Layer") {}

PhLayer::PhLayer(const std::string &name) : _impl(std::make_unique<Impl>()) {
  setName(name);
}

PhLayer::~PhLayer() = default;

bool PhLayer::acceptsComponent(const PhComponent &component) const {
  return dynamic_cast<const PhLayerComponent *>(&component) != nullptr;
}

std::unique_ptr<PhSceneNode> PhLayer::makeNode(const std::string &name) const {
  return std::make_unique<PhLayer>(name);
}

bool PhLayer::acceptsChild(const PhSceneNode &child) const {
  return dynamic_cast<const PhLayer *>(&child) != nullptr;
}

std::shared_ptr<PhComponent>
PhLayer::makeComponent(const std::string &typeName) const {
  auto made = phMakeNodeComponent(typeName);
  return made && acceptsComponent(*made) ? made : nullptr;
}

void PhLayer::onParentChanged() {
  // Another's layout may place it from here on, or none.
  setPlacement(std::nullopt);
  applyPreferredSize();
}

void PhLayer::onComponentAdded(PhComponent &) { applyPreferredSize(); }

void PhLayer::setPlacement(const std::optional<PhLayerPlacement> &placement) {
  if (_impl->placement == placement)
    return;
  const PhVector2f position = _impl->shownPosition;
  const PhVector2f size = _impl->shownSize;
  _impl->placement = placement;
  _impl->show();
  if (_impl->shownPosition != position)
    notifyPropertyChanged("position");
  if (_impl->shownSize != size)
    notifyPropertyChanged("size");
}

const std::optional<PhLayerPlacement> &PhLayer::placement() const {
  return _impl->placement;
}
const PhVector2f &PhLayer::ownPosition() const { return _impl->position; }
const PhVector2f &PhLayer::ownSize() const { return _impl->size; }

bool PhLayer::isPropertyLocked(std::string_view name) const {
  if (PhSceneNode::isPropertyLocked(name))
    return true;
  if (!_impl->placement)
    return false;
  const auto placed = placedProperties();
  return std::ranges::find(placed, name) != placed.end() ||
         std::ranges::find(placed, name.substr(0, name.find('.'))) !=
             placed.end();
}

std::vector<std::string> PhLayer::placedProperties() const {
  const auto &placement = _impl->placement;
  if (!placement)
    return {};
  if (placement->width && placement->height)
    return {"position", "size"};
  if (placement->width)
    return {"position", "size.x"};
  if (placement->height)
    return {"position", "size.y"};
  return {"position"};
}

void PhLayer::writeSavedState(PhArchive &node,
                              const PhArchiveRefResolver &refs) const {
  if (!_impl->placement)
    return;
  PhLayer own;
  own.setPosition(_impl->position);
  own.setSize(_impl->size);
  const PhArchive written = PhReflectionArchive::save(
      &own, PhTypeRegistry::getType<PhLayer>(), &refs);
  for (const char *name : {"position", "size"})
    if (const PhArchive *value = written.find(name))
      node[name] = *value;
}

const PhVector2f &PhLayer::position() const { return _impl->shownPosition; }
void PhLayer::setPosition(const PhVector2f &pos) {
  if (fuzzyEqual(_impl->position.x(), pos.x()) &&
      fuzzyEqual(_impl->position.y(), pos.y()))
    return;
  _impl->position = pos;
  _impl->show();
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
const PhVector2f &PhLayer::size() const { return _impl->shownSize; }
bool PhLayer::hasAuthoredSize() const { return _impl->sizeAuthored; }

void PhLayer::setSizeIfUnauthored(const PhVector2f &sz) {
  if (_impl->sizeAuthored || (fuzzyEqual(_impl->size.x(), sz.x()) &&
                              fuzzyEqual(_impl->size.y(), sz.y())))
    return;
  _impl->size = sz;
  _impl->show();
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
  for (auto *component : allComponents()) {
    if (!component)
      continue;
    const PhVector2f preferred = component->preferredLayerSize();
    if (preferred.x() > 0.0f && preferred.y() > 0.0f) {
      setSizeIfUnauthored(preferred);
      return;
    }
  }
}
void PhLayer::setSize(const PhVector2f &chosen) {
  PhVector2f sz = chosen;
  // A side a layout decides comes back as it was read, when the other is
  // edited: that is no choice of it.
  if (const auto &placement = _impl->placement) {
    if (placement->width && fuzzyEqual(*placement->width, sz.x()))
      sz.x() = _impl->size.x();
    if (placement->height && fuzzyEqual(*placement->height, sz.y()))
      sz.y() = _impl->size.y();
  }
  // Marked before the early-out: asking for the size it already has is still
  // choosing it, and a node saved at exactly the default would otherwise look
  // unchosen when it came back.
  _impl->sizeAuthored = true;
  if (fuzzyEqual(_impl->size.x(), sz.x()) &&
      fuzzyEqual(_impl->size.y(), sz.y()))
    return;
  _impl->size = sz;
  _impl->show();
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
bool PhLayer::isDrawnAsOne() const {
  return std::ranges::any_of(allComponents(), [](const auto *component) {
    return component && component->isEnabled() && component->drawsAsOne();
  });
}
float PhLayer::drawnOpacity() const {
  return isDrawnAsOne() ? 1.0f : _impl->opacity;
}
PhMatrix4f PhLayer::worldMatrix() const {
  float rad = deg2rad(_impl->rotation);
  Eigen::Affine3f local =
      Eigen::Translation3f(position().x(), position().y(), 0.0f) *
      Eigen::AngleAxisf(rad, Eigen::Vector3f::UnitZ()) *
      Eigen::Scaling(_impl->scale.x(), _impl->scale.y(), 1.0f);
  PhMatrix4f localMat(local.matrix());
  if (auto *parentLayer = parent())
    return parentLayer->worldMatrix() * localMat;
  return localMat;
}

PhMatrix4f PhLayer::renderMatrix() const {
  Eigen::Affine3f geom =
      Eigen::Scaling(size().x(), size().y(), 1.0f) *
      Eigen::Translation3f(-_impl->pivot.x(), -_impl->pivot.y(), 0.0f);
  return worldMatrix() * PhMatrix4f(geom.matrix());
}

PhRectf PhLayer::localBounds() const {
  const auto &sz = _impl->shownSize;
  const auto &piv = _impl->pivot;
  return PhRectf(-piv.x() * sz.x(), -piv.y() * sz.y(), sz.x(), sz.y());
}

namespace {

PhVectorTransform flat(const PhMatrix4f &m) {
  return {m(0, 0), m(1, 0), m(0, 1), m(1, 1), m(0, 3), m(1, 3)};
}

PhRectf around(const PhRectf &rect, const PhVectorTransform &places) {
  const auto at = [&](float x, float y) {
    return PhVectorTransforms::moved(places, {x, y});
  };
  const PhVector2f tl = rect.min(), br = rect.max();
  PhRectf bounds(at(tl.x(), tl.y()), PhVector2f(0.0f, 0.0f));
  bounds.expand(at(br.x(), tl.y()));
  bounds.expand(at(br.x(), br.y()));
  bounds.expand(at(tl.x(), br.y()));
  return bounds;
}

} // namespace

PhRectf PhLayer::worldBounds() const {
  return around(localBounds(), flat(worldMatrix()));
}

bool PhLayer::containsPoint(const PhVector2f &canvasPos) const {
  PhMatrix4f inv = worldMatrix().inverse();
  PhVector2f local(
      inv(0, 0) * canvasPos.x() + inv(0, 1) * canvasPos.y() + inv(0, 3),
      inv(1, 0) * canvasPos.x() + inv(1, 1) * canvasPos.y() + inv(1, 3));
  return localBounds().contains(local);
}

std::vector<PhVectorTransform> PhLayer::shownParts() const {
  std::vector<PhVectorTransform> parts;
  for (const auto *component : allComponents())
    if (component && component->isEnabled()) {
      const auto own = component->shownParts();
      parts.insert(parts.end(), own.begin(), own.end());
    }
  if (parts.empty())
    parts.push_back(PhVectorTransforms::kIdentity);
  const PhVectorTransform toCanvas = flat(renderMatrix());
  for (PhVectorTransform &part : parts)
    part = PhVectorTransforms::joined(part, toCanvas);
  return parts;
}

bool PhLayer::isShownAt(const PhVector2f &canvasPos) const {
  return std::ranges::any_of(shownParts(), [&](const auto &part) {
    const auto back = PhVectorTransforms::inverted(part);
    return back && PhRectf(0.0f, 0.0f, 1.0f, 1.0f)
                       .contains(PhVectorTransforms::moved(*back, canvasPos));
  });
}

PhRectf PhLayer::shownBounds() const {
  std::optional<PhRectf> bounds;
  for (const PhVectorTransform &part : shownParts()) {
    const PhRectf own = around({0.0f, 0.0f, 1.0f, 1.0f}, part);
    bounds = bounds ? bounds->merged(own) : own;
  }
  return *bounds;
}

std::optional<PhLayerFrame> PhLayer::shownFrame() const {
  for (const auto *component : allComponents())
    if (component && component->isEnabled())
      if (auto frame = component->shownFrame()) {
        const PhVector2f &whole = size();
        const PhRectf &rect = frame->rect;
        frame->rect = {(rect.x() - _impl->pivot.x()) * whole.x(),
                       (rect.y() - _impl->pivot.y()) * whole.y(),
                       rect.width() * whole.x(), rect.height() * whole.y()};
        return frame;
      }
  return std::nullopt;
}

PhRectf PhLayer::frameRect() const {
  const auto frame = shownFrame();
  return frame ? frame->rect : localBounds();
}

PhRectf PhLayer::worldFrame() const {
  return around(frameRect(), flat(worldMatrix()));
}

PhLayer *PhLayer::createChild(const std::string &name) {
  return addChild(std::make_unique<PhLayer>(name));
}

void PhLayer::rewind() {
  for (auto *c : allComponents())
    c->onRewind();
  for (auto *child : children())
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
      .base<PhSceneNode>()
      .scriptable()
      .typeMeta(PhMeta::ComponentBase, "LayerComponent")
      .typeMeta(PhMeta::TransformProperties,
                "position rotation scale size pivot opacity")
      .property("position", &PhLayer::position, &PhLayer::setPosition)
      .meta(PhMeta::Decimals, 1)
      .meta(PhMeta::Step, 1.0)
      .property("rotation", &PhLayer::rotation, &PhLayer::setRotation)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Decimals, 2)
      .meta(PhMeta::Step, 1.0)
      .property("scale", &PhLayer::scale, &PhLayer::setScale)
      .property("size", &PhLayer::size, &PhLayer::setSize)
      .meta(PhMeta::Decimals, 1)
      .meta(PhMeta::Step, 1.0)
      // A new layer's size is nobody's choice: going back to it would shrink
      // what the layer shows to a default square.
      .meta(PhMeta::KeptOnReset)
      .property("pivot", &PhLayer::pivot, &PhLayer::setPivot)
      .property("opacity", &PhLayer::opacity, &PhLayer::setOpacity)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .readOnlyProperty("parent", &PhLayer::parent)
      .readOnlyProperty("children", &PhLayer::children)
      .readOnlyProperty("components", &PhLayer::allComponents<>)
      .method("createChild", &PhLayer::createChild)
      .params({"name"})
      .defaults({"Layer"})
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
      .method("allComponents", &PhLayer::allComponents<>);
}
