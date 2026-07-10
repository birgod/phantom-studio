#include "PhTimelinePlayer.hpp"
#include "PhScene.hpp"
#include <algorithm>
#include <cmath>

std::vector<std::string> PhTimelinePlayer::sourcePaths() const {
  std::vector<std::string> paths;
  auto add = [&](const std::string &p) {
    if (std::find(paths.begin(), paths.end(), p) == paths.end())
      paths.push_back(p);
  };
  for (const auto &track : _timeline.tracks()) {
    if (track.kind != PhTimelineTrackKind::Animation)
      continue;
    for (const auto &clip : track.clips)
      for (const auto &tr : clip.animation.tracks())
        add(tr.path());
  }
  return paths;
}

PhAnimationBinding *PhTimelinePlayer::findBinding(const std::string &path) {
  for (auto &b : _bindings)
    if (b.path() == path)
      return &b;
  return nullptr;
}

void PhTimelinePlayer::syncBindings() {
  for (const auto &p : sourcePaths())
    if (!findBinding(p))
      _bindings.emplace_back(p, _defaultTarget);
}

void PhTimelinePlayer::setTimeline(PhTimeline timeline) {
  _timeline = std::move(timeline);
  syncBindings();
}

void PhTimelinePlayer::setBindings(std::vector<PhAnimationBinding> bindings) {
  _bindings = std::move(bindings);
  syncBindings();
}

void PhTimelinePlayer::setTarget(const std::string &path,
                                 const std::string &objectId) {
  if (auto *b = findBinding(path))
    b->setObjectId(objectId);
  else
    _bindings.emplace_back(path, objectId);
}

void PhTimelinePlayer::setTargetAll(const std::string &objectId) {
  _defaultTarget = objectId;
  syncBindings();
  for (auto &b : _bindings)
    b.setObjectId(objectId);
}

void PhTimelinePlayer::stop() {
  _playing = false;
  _time = 0.0;
}

void PhTimelinePlayer::advance(double deltaTime) {
  if (!_playing)
    return;
  _time += deltaTime * _speed;
  const double dur = duration();
  if (dur <= 0.0)
    return;
  if (_loop) {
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

void PhTimelinePlayer::resolve(PhScene *scene) {
  syncBindings();
  for (auto &b : _bindings)
    b.resolve(scene);
}

void PhTimelinePlayer::evaluate(PhScene *scene) {
  resolve(scene);
  for (const auto &sample : _timeline.sampleAll(_time)) {
    if (!sample.value.isValid())
      continue;
    if (auto *b = findBinding(sample.path))
      b->apply(sample.value);
  }
}
