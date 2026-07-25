#include "PhAnimationComponent2d.hpp"
#include "PhAnimationClipResource.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"

PhAnimationComponent2d::PhAnimationComponent2d() { setName("Animation"); }

PhAnimationComponent2d::~PhAnimationComponent2d() = default;

PhScene *PhAnimationComponent2d::scene() const {
  PhNode2d *node = getNode();
  return node ? node->getScene() : nullptr;
}

PhSharedRef<PhAnimationClipResource>
PhAnimationComponent2d::clipResource() const {
  return _clipRef.shared();
}

void PhAnimationComponent2d::setClipResource(
    PhSharedRef<PhAnimationClipResource> resource) {
  if (_clipRef.shared() == resource.shared())
    return;
  _clipRef.set(resource.shared());
  syncClipOverride();
  notifyPropertyChanged("clipResource");
}

void PhAnimationComponent2d::syncClipOverride() {
  if (auto *resource = _clipRef.get()) {
    if (!resource->isLoaded())
      resource->load();
    _player.setClipOverride(&resource->clip());
  } else {
    _player.setClipOverride(nullptr);
  }
}

std::string PhAnimationComponent2d::targetId() const {
  for (const auto &b : _player.bindings())
    if (!b.objectId().empty())
      return b.objectId();
  return {};
}

void PhAnimationComponent2d::setTargetId(const std::string &objectId) {
  _player.setTargetAll(objectId);
}

void PhAnimationComponent2d::evaluateNow() {
  if (auto *s = scene())
    _player.evaluate(s);
}

void PhAnimationComponent2d::onLoad() { _clipRef.setActive(true); }

void PhAnimationComponent2d::onUnload() { _clipRef.setActive(false); }

void PhAnimationComponent2d::onStart() {
  syncClipOverride();
  if (auto *s = scene())
    _player.resolve(s);
  if (_autoPlay)
    _player.play();
}

void PhAnimationComponent2d::onUpdate(double deltaTime) {
  auto *s = scene();
  if (!s)
    return;
  _player.advance(deltaTime);
  _player.evaluate(s);
}

PH_REGISTRATION {
  PhType<PhAnimationComponent2d>("PhAnimationComponent2d")
      .module("Phantom.Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .property("clipResource", &PhAnimationComponent2d::clipResource,
                &PhAnimationComponent2d::setClipResource)
      .property("clip", &PhAnimationComponent2d::getClip,
                &PhAnimationComponent2d::setClip)
      .property("sequence", &PhAnimationComponent2d::getSequence,
                &PhAnimationComponent2d::setSequence)
      .property("useSequence", &PhAnimationComponent2d::useSequence,
                &PhAnimationComponent2d::setUseSequence)
      .property("bindings", &PhAnimationComponent2d::getBindings,
                &PhAnimationComponent2d::setBindings)
      .property("targetId", &PhAnimationComponent2d::targetId,
                &PhAnimationComponent2d::setTargetId)
      .property("autoPlay", &PhAnimationComponent2d::autoPlay,
                &PhAnimationComponent2d::setAutoPlay)
      .property("speed", &PhAnimationComponent2d::speed,
                &PhAnimationComponent2d::setSpeed)
      .readonly_property("playing", &PhAnimationComponent2d::playing)
      .method("play", &PhAnimationComponent2d::play)
      .method("pause", &PhAnimationComponent2d::pause)
      .method("stop", &PhAnimationComponent2d::stop);
}
