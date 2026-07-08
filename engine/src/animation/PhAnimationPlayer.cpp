#include "PhAnimationPlayer.hpp"
#include "PhObject.hpp"
#include "PhPropertyEditSession.hpp"
#include "PhScene.hpp"

void PhAnimationPlayer::syncBindings() {
  const size_t trackCount = activeClip().tracks().size();
  if (_bindings.size() != trackCount)
    _bindings.resize(trackCount);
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

void PhAnimationPlayer::setTarget(size_t trackIndex, std::string objectId) {
  syncBindings();
  if (trackIndex < _bindings.size())
    _bindings[trackIndex].setObjectId(std::move(objectId));
}

void PhAnimationPlayer::setTargetAll(const std::string &objectId) {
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
  const double dur = activeClip().effectiveDuration();
  if (dur > 0.0 && !activeClip().loop()) {
    // Clamp and auto-stop at the ends of a non-looping clip.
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
  const PhAnimationClip &clip = activeClip();
  const double ct = clip.mapTime(_time);
  const auto &tracks = clip.tracks();
  for (size_t i = 0; i < tracks.size(); ++i) {
    if (tracks[i].empty() || i >= _bindings.size())
      continue;
    PhObject *obj = _bindings[i].object();
    if (!obj)
      continue;
    PhVariant value = tracks[i].sample(ct);
    if (!value.isValid())
      continue;
    PhPropertyEditSession::applyDirect(obj, tracks[i].path(), value);
  }
}
