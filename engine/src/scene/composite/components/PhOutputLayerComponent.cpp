#include "scene/composite/components/PhOutputLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/output/PhOutputResource.hpp"

struct PhOutputLayerComponent::Impl {
  PhOutputSignal signal = PhOutputSignal::Picture;
  bool outputEnabled = false;
  // Holds the enable claim while this component is loaded, so a device is
  // online exactly while something is pointed at it.
  PhRef<PhOutputResource> target;
};

PhOutputLayerComponent::PhOutputLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhOutputLayerComponent::~PhOutputLayerComponent() = default;

void PhOutputLayerComponent::setOutputEnabled(bool enabled) {
  if (_impl->outputEnabled == enabled)
    return;
  _impl->outputEnabled = enabled;
  notifyPropertyChanged("outputEnabled");
}

bool PhOutputLayerComponent::isOutputEnabled() const {
  return _impl->outputEnabled;
}

void PhOutputLayerComponent::setTarget(PhRef<PhOutputResource> target) {
  if (_impl->target.shared() == target.shared())
    return;
  _impl->target = target.shared();
  notifyPropertyChanged("target");
}

PhRef<PhOutputResource> PhOutputLayerComponent::getTarget() const {
  return _impl->target.shared();
}

// The base call is not ceremony: PhSceneObject::onLoad is where the script
// hook is dispatched from, so an override that skips it silently stops
// onLoad/onUnload reaching any script on this object.
void PhOutputLayerComponent::onLoad() { PhLayerComponent::onLoad(); }

void PhOutputLayerComponent::onUnload() { PhLayerComponent::onUnload(); }

void PhOutputLayerComponent::setSignal(PhOutputSignal signal) {
  if (_impl->signal == signal)
    return;
  _impl->signal = signal;
  notifyPropertyChanged("signal");
}

PhOutputSignal PhOutputLayerComponent::getSignal() const {
  return _impl->signal;
}

PH_REGISTRATION {
  PhType<PhOutputLayerComponent>("OutputLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::RequiresComponents, "CanvasLayerComponent")
      .property(
          "outputEnabled",
          [](const PhOutputLayerComponent &o) { return o.isOutputEnabled(); },
          [](PhOutputLayerComponent &o, bool v) { o.setOutputEnabled(v); })
      .property("target", &PhOutputLayerComponent::getTarget,
                &PhOutputLayerComponent::setTarget)
      .property("signal", &PhOutputLayerComponent::getSignal,
                &PhOutputLayerComponent::setSignal)
      .meta(PhMeta::Description,
            "What of the canvas this device gets. For an external keyer, give "
            "the canvas a transparent background and two outputs: Fill to one "
            "device, Key to the other. They are always of the same frame. Fill "
            "is shaped (already scaled by the key); Unshaped Fill is for a "
            "keyer that scales it itself.");
}
