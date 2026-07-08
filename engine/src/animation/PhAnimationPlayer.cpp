#include "PhAnimationPlayer.hpp"
#include "PhScene.hpp"
#include <algorithm>

PhAnimationBinding *PhAnimationPlayer::findBinding(const std::string &path) {
  for (auto &b : _bindings)
    if (b.path() == path)
      return &b;
  return nullptr;
}

std::vector<std::string> PhAnimationPlayer::sourcePaths() const {
  std::vector<std::string> paths;
  auto add = [&](const std::string &p) {
    if (std::find(paths.begin(), paths.end(), p) == paths.end())
      paths.push_back(p);
  };
  if (_useSequence) {
    for (const auto &item : _sequence.items())
      for (const auto &tr : item.clip.tracks())
        add(tr.path());
  } else {
    for (const auto &tr : activeClip().tracks())
      add(tr.path());
  }
  return paths;
}

void PhAnimationPlayer::syncBindings() {
  for (const auto &p : sourcePaths())
    if (!findBinding(p))
      _bindings.emplace_back(p, _defaultTarget);
}

void PhAnimationPlayer::setClip(PhAnimationClip clip) {
  _clip = std::move(clip);
  syncBindings();
}

void PhAnimationPlayer::setClipOverride(const PhAnimationClip *clip) {
  _clipOverride = clip;
  syncBindings();
}

void PhAnimationPlayer::setSequence(PhSequence sequence) {
  _sequence = std::move(sequence);
  syncBindings();
}

void PhAnimationPlayer::setUseSequence(bool useSequence) {
  _useSequence = useSequence;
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

double PhAnimationPlayer::sourceDuration() const {
  return _useSequence ? _sequence.effectiveDuration()
                      : activeClip().effectiveDuration();
}

bool PhAnimationPlayer::sourceLoops() const {
  return _useSequence ? false : activeClip().loop();
}

std::vector<PhAnimationClip::Sample>
PhAnimationPlayer::sampleSource(double time) const {
  return _useSequence ? _sequence.sampleAll(time)
                      : activeClip().sampleAll(time);
}

void PhAnimationPlayer::advance(double deltaTime) {
  if (!_playing)
    return;
  _time += deltaTime * _speed;
  const double dur = sourceDuration();
  if (dur > 0.0 && !sourceLoops()) {
    if (_time >= dur) {
      _time = dur;
      _playing = false;
    } else if (_time < 0.0) {
      _time = 0.0;
      _playing = false;
    }
  }
}

void PhAnimationPlayer::resolve(PhScene *scene) {
  syncBindings();
  for (auto &b : _bindings)
    b.resolve(scene);
}

void PhAnimationPlayer::evaluate(PhScene *scene) {
  resolve(scene);
  for (const auto &sample : sampleSource(_time)) {
    if (!sample.value.isValid())
      continue;
    if (auto *b = findBinding(sample.path))
      b->apply(sample.value);
  }
}
