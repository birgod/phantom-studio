#include "scene/composite/components/PhAnimationLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "scene/composite/PhLayer.hpp"

PhAnimationLayerComponent::PhAnimationLayerComponent() { setName("Animation"); }

PhAnimationLayerComponent::~PhAnimationLayerComponent() = default;

PhScene *PhAnimationLayerComponent::scene() const {
  PhLayer *node = getLayer();
  return node ? node->getScene() : nullptr;
}

PhRef<PhAnimationClipResource> PhAnimationLayerComponent::clipResource() const {
  return _clipRef.shared();
}

void PhAnimationLayerComponent::setClipResource(
    PhRef<PhAnimationClipResource> resource) {
  if (_clipRef.shared() == resource.shared())
    return;
  _clipRef = resource.shared();
  syncClipOverride();
  notifyPropertyChanged("clipResource");
}

void PhAnimationLayerComponent::syncClipOverride() {
  if (auto *resource = _clipRef.get()) {
    if (!resource->isLoaded())
      resource->load();
    _player.setClipOverride(&resource->clip());
  } else {
    _player.setClipOverride(nullptr);
  }
}

std::string PhAnimationLayerComponent::targetId() const {
  for (const auto &b : _player.bindings())
    if (!b.objectId().empty())
      return b.objectId();
  return {};
}

void PhAnimationLayerComponent::setTargetId(const std::string &objectId) {
  _player.setTargetAll(objectId);
}

void PhAnimationLayerComponent::evaluateNow() {
  if (auto *s = scene())
    _player.evaluate(s);
}

void PhAnimationLayerComponent::onStart() {
  syncClipOverride();
  if (auto *s = scene())
    _player.resolve(s);
  if (_autoPlay)
    _player.play();
}

void PhAnimationLayerComponent::onUpdate(double deltaTime) {
  auto *s = scene();
  if (!s)
    return;
  _player.advance(deltaTime);
  _player.evaluate(s);
}

PH_REGISTRATION {
  PhType<PhAnimationLayerComponent>("AnimationLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .property("clipResource", &PhAnimationLayerComponent::clipResource,
                &PhAnimationLayerComponent::setClipResource)
      .property("clip", &PhAnimationLayerComponent::getClip,
                &PhAnimationLayerComponent::setClip)
      .property("bindings", &PhAnimationLayerComponent::getBindings,
                &PhAnimationLayerComponent::setBindings)
      .property("targetId", &PhAnimationLayerComponent::targetId,
                &PhAnimationLayerComponent::setTargetId)
      .property("autoPlay", &PhAnimationLayerComponent::autoPlay,
                &PhAnimationLayerComponent::setAutoPlay)
      .property("speed", &PhAnimationLayerComponent::speed,
                &PhAnimationLayerComponent::setSpeed)
      .readonly_property("playing", &PhAnimationLayerComponent::playing)
      .method("play", &PhAnimationLayerComponent::play)
      .method("pause", &PhAnimationLayerComponent::pause)
      .method("stop", &PhAnimationLayerComponent::stop);
}
