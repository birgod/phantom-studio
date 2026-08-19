#include "PhOutputComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhOutputResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include <cmath>

struct PhOutputComponent2d::Impl {
  bool outputEnabled = false;
  // Holds the enable claim while this component is loaded, so a device is
  // online exactly while something is pointed at it.
  PhResourceRef<PhOutputResource> target;
};

PhOutputComponent2d::PhOutputComponent2d() : _impl(std::make_unique<Impl>()) {}
PhOutputComponent2d::~PhOutputComponent2d() = default;

void PhOutputComponent2d::setOutputEnabled(bool enabled) {
  if (_impl->outputEnabled == enabled)
    return;
  _impl->outputEnabled = enabled;
  notifyPropertyChanged("outputEnabled");
}

bool PhOutputComponent2d::isOutputEnabled() const {
  return _impl->outputEnabled;
}

void PhOutputComponent2d::setTarget(PhSharedRef<PhOutputResource> target) {
  if (_impl->target.shared() == target.shared())
    return;
  _impl->target.set(target.shared());
  // Take the device's resolution, unless a size has been chosen. Asking only
  // when the component is added would never do: the device is picked *after*
  // the node exists, so that is the moment the answer becomes available.
  // setSizeIfUnauthored and not setSize -- a size someone typed, or a scene
  // file restored, is a decision and outranks the device's suggestion.
  if (auto *node = getNode(); node && _impl->target)
    node->setSizeIfUnauthored(preferredNodeSize());
  // A different device may want a different pixel layout, and the surface can
  // only be in one -- onStop drops it and the next render builds it again.
  onStop();
  notifyPropertyChanged("target");
}

PhSharedRef<PhOutputResource> PhOutputComponent2d::getTarget() const {
  return _impl->target.shared();
}

// The base call is not ceremony: PhSceneObject::onLoad is where the script
// hook is dispatched from, so an override that skips it silently stops
// onLoad/onUnload reaching any script on this object.
void PhOutputComponent2d::onLoad() {
  PhCanvasComponent2d::onLoad();
  _impl->target.setActive(true);
}

void PhOutputComponent2d::onUnload() {
  _impl->target.setActive(false);
  PhCanvasComponent2d::onUnload();
}

void PhOutputComponent2d::setResolution(const PhVector2i &resolution) {
  if (auto *node = getNode(); node && resolution.x() > 0 && resolution.y() > 0)
    node->setSize({static_cast<float>(resolution.x()),
                   static_cast<float>(resolution.y())});
}

PhVector2i PhOutputComponent2d::getResolution() const {
  auto *node = getNode();
  if (!node)
    return {0, 0};
  // Rounded, not truncated: a surface dragged to 1919.6 is one someone meant
  // to be 1920, and reporting 1919 would make the number look wrong.
  return {static_cast<int>(std::lround(node->size().x())),
          static_cast<int>(std::lround(node->size().y()))};
}

PhGpuTextureFormat PhOutputComponent2d::surfaceFormat() const {
  return _impl->target ? _impl->target->surfaceFormat()
                       : PhCanvasComponent2d::surfaceFormat();
}

PhVector2f PhOutputComponent2d::preferredNodeSize() const {
  if (!_impl->target)
    return PhCanvasComponent2d::preferredNodeSize();
  const PhVector2i resolution = _impl->target->defaultResolution();
  return {static_cast<float>(resolution.x()),
          static_cast<float>(resolution.y())};
}

PH_REGISTRATION {
  PhType<PhOutputComponent2d>("OutputComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhCanvasComponent2d>()
      .type_meta(PhMeta::NodePreset, "Output")
      .type_meta(PhMeta::PresetCategory, "Output")
      .type_meta(PhMeta::Unique, true)
      .property(
          "outputEnabled",
          [](const PhOutputComponent2d &o) { return o.isOutputEnabled(); },
          [](PhOutputComponent2d &o, bool v) { o.setOutputEnabled(v); })
      .property("target", &PhOutputComponent2d::getTarget,
                &PhOutputComponent2d::setTarget)
      // The node's size under the name an output wants for it. Transient: the
      // node serializes its own size, and writing it twice would let the two
      // copies disagree about which is true.
      .property(
          "resolution",
          [](const PhOutputComponent2d &o) { return o.getResolution(); },
          [](PhOutputComponent2d &o, const PhVector2i &v) {
            o.setResolution(v);
          })
      .meta(PhMeta::Transient, true);
}
