#include "animation/PhAnimationPlayer.hpp"

#include "scene/PhScene.hpp"

#include <cmath>

PhAnimationBinding *PhAnimationPlayer::findBinding(const std::string &path) {
  for (auto &b : _bindings)
    if (b.path() == path)
      return &b;
  return nullptr;
}

void PhAnimationPlayer::syncBindings() {
  for (const auto &tr : activeClip().tracks())
    if (!findBinding(tr.path()))
      _bindings.emplace_back(tr.path(), _defaultTarget);
}

void PhAnimationPlayer::setClip(PhAnimationClip clip) {
  _clip = std::move(clip);
  syncBindings();
}

void PhAnimationPlayer::setClipOverride(const PhAnimationClip *clip) {
  _clipOverride = clip;
  syncBindings();
}

void PhAnimationPlayer::setBindings(std::vector<PhAnimationBinding> bindings) {
  _bindings = std::move(bindings);
  syncBindings();
}

void PhAnimationPlayer::setTarget(const std::string &path,
                                  const std::string &objectId) {
  if (auto *b = findBinding(path))
    b->setObjectId(objectId);
  else
    _bindings.emplace_back(path, objectId);
}

void PhAnimationPlayer::setTargetAll(const std::string &objectId) {
  _defaultTarget = objectId;
  syncBindings();
  for (auto &b : _bindings)
    b.setObjectId(objectId);
}

void PhAnimationPlayer::stop() {
  _playing = false;
  _time = 0.0;
}

void PhAnimationPlayer::advance(double deltaTime) {
  if (!_playing)
    return;
  _time += deltaTime * _speed;
  const double dur = duration();
  if (dur <= 0.0)
    return;
  if (activeClip().loop()) {
    // Round within the clip, so time() says where in it the playhead is (as
    // a looping timeline's does), not how long it has played.
    _time = std::fmod(_time, dur);
    if (_time < 0.0)
      _time += dur;
  } else if (_time >= dur) {
    _time = dur;
    _playing = false;
  } else if (_time < 0.0) {
    _time = 0.0;
    _playing = false;
  }
}

void PhAnimationPlayer::resolve(PhScene *scene,
                                const PhAnimationNodeFinder &findNode) {
  syncBindings();
  for (auto &b : _bindings)
    b.resolve(scene, findNode);
}

void PhAnimationPlayer::evaluate(PhScene *scene,
                                 const PhAnimationNodeFinder &findNode) {
  resolve(scene, findNode);
  for (const auto &sample : activeClip().sampleAll(_time)) {
    if (!sample.value.isValid())
      continue;
    if (auto *b = findBinding(sample.path))
      b->apply(sample.value);
  }
}
