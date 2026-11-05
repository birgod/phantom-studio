#include "PhOutputComponent2d.hpp"
#include "PhOutputResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"

struct PhOutputComponent2d::Impl {
  PhLayerSignal signal = PhLayerSignal::Picture;
  bool outputEnabled = false;
  // Holds the enable claim while this component is loaded, so a device is
  // online exactly while something is pointed at it.
  PhResourceClaim<PhOutputResource> target;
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
  notifyPropertyChanged("target");
}

PhSharedRef<PhOutputResource> PhOutputComponent2d::getTarget() const {
  return _impl->target.shared();
}

// The base call is not ceremony: PhSceneObject::onLoad is where the script
// hook is dispatched from, so an override that skips it silently stops
// onLoad/onUnload reaching any script on this object.
void PhOutputComponent2d::onLoad() {
  PhComponent2d::onLoad();
  _impl->target.setActive(true);
}

void PhOutputComponent2d::onUnload() {
  _impl->target.setActive(false);
  PhComponent2d::onUnload();
}

void PhOutputComponent2d::setSignal(PhLayerSignal signal) {
  if (_impl->signal == signal)
    return;
  _impl->signal = signal;
  notifyPropertyChanged("signal");
}

PhLayerSignal PhOutputComponent2d::getSignal() const { return _impl->signal; }

PH_REGISTRATION {
  PhType<PhOutputComponent2d>("OutputComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::RequiresComponents, "CanvasComponent2d")
      .property(
          "outputEnabled",
          [](const PhOutputComponent2d &o) { return o.isOutputEnabled(); },
          [](PhOutputComponent2d &o, bool v) { o.setOutputEnabled(v); })
      .property("target", &PhOutputComponent2d::getTarget,
                &PhOutputComponent2d::setTarget)
      .property("signal", &PhOutputComponent2d::getSignal,
                &PhOutputComponent2d::setSignal)
      .meta(PhMeta::Description,
            "What of the canvas this device gets. For an external keyer, give "
            "the canvas a transparent background and two outputs: Fill to one "
            "device, Key to the other. They are always of the same frame. Fill "
            "is shaped (already scaled by the key); Unshaped Fill is for a "
            "keyer that scales it itself.");
}
