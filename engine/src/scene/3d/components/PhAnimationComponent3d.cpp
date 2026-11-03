#include "PhAnimationComponent3d.hpp"
#include "PhAnimationClipResource.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

PhAnimationComponent3d::PhAnimationComponent3d() { setName("Animation"); }

PhAnimationComponent3d::~PhAnimationComponent3d() = default;

PhScene *PhAnimationComponent3d::scene() const {
  PhNode3d *node = getNode();
  return node ? node->getScene() : nullptr;
}

PhSharedRef<PhAnimationClipResource>
PhAnimationComponent3d::clipResource() const {
  return _clipRef.shared();
}

void PhAnimationComponent3d::setClipResource(
    PhSharedRef<PhAnimationClipResource> resource) {
  if (_clipRef.shared() == resource.shared())
    return;
  _clipRef.set(resource.shared());
  syncClipOverride();
  notifyPropertyChanged("clipResource");
}

void PhAnimationComponent3d::syncClipOverride() {
  if (auto *resource = _clipRef.get()) {
    if (!resource->isLoaded())
      resource->load();
    _player.setClipOverride(&resource->clip());
  } else {
    _player.setClipOverride(nullptr);
  }
}

std::string PhAnimationComponent3d::targetId() const {
  for (const auto &b : _player.bindings())
    if (!b.objectId().empty())
      return b.objectId();
  return {};
}

void PhAnimationComponent3d::setTargetId(const std::string &objectId) {
  _player.setTargetAll(objectId);
}

void PhAnimationComponent3d::evaluateNow() {
  if (auto *s = scene())
    _player.evaluate(s, nodeFinder());
}

PhAnimationNodeFinder PhAnimationComponent3d::nodeFinder() const {
  // "Body/Head" is a node; "Body/Head#MorphTargetsComponent3d", that node's
  // component of that type.
  return [node = getNode()](const std::string &path) -> PhObject * {
    if (!node)
      return nullptr;
    const size_t hash = path.rfind('#');
    if (hash == std::string::npos)
      return node->findByPath(path);
    PhNode3d *owner = node->findByPath(path.substr(0, hash));
    return owner ? owner->findComponent(path.substr(hash + 1)) : nullptr;
  };
}

void PhAnimationComponent3d::onLoad() { _clipRef.setActive(true); }

void PhAnimationComponent3d::onUnload() { _clipRef.setActive(false); }

void PhAnimationComponent3d::onStart() {
  syncClipOverride();
  if (auto *s = scene())
    _player.resolve(s, nodeFinder());
  if (_autoPlay)
    _player.play();
}

void PhAnimationComponent3d::onUpdate(double deltaTime) {
  auto *s = scene();
  if (!s)
    return;
  _player.advance(deltaTime);
  _player.evaluate(s, nodeFinder());
}

PH_REGISTRATION {
  PhType<PhAnimationComponent3d>("AnimationComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property("clipResource", &PhAnimationComponent3d::clipResource,
                &PhAnimationComponent3d::setClipResource)
      .property("clip", &PhAnimationComponent3d::getClip,
                &PhAnimationComponent3d::setClip)
      .property("bindings", &PhAnimationComponent3d::getBindings,
                &PhAnimationComponent3d::setBindings)
      .property("targetId", &PhAnimationComponent3d::targetId,
                &PhAnimationComponent3d::setTargetId)
      .property("autoPlay", &PhAnimationComponent3d::autoPlay,
                &PhAnimationComponent3d::setAutoPlay)
      .property("speed", &PhAnimationComponent3d::speed,
                &PhAnimationComponent3d::setSpeed)
      .readonly_property("playing", &PhAnimationComponent3d::playing)
      .method("play", &PhAnimationComponent3d::play)
      .method("pause", &PhAnimationComponent3d::pause)
      .method("stop", &PhAnimationComponent3d::stop);
}
