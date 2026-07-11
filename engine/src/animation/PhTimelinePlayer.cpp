#include "PhTimelinePlayer.hpp"
#include "PhScene.hpp"
#include "PhVariant.hpp"
#include <algorithm>
#include <cmath>

std::vector<std::string> PhTimelinePlayer::sourcePaths() const {
  std::vector<std::string> paths;
  auto add = [&](const std::string &p) {
    if (std::find(paths.begin(), paths.end(), p) == paths.end())
      paths.push_back(p);
  };
  for (const auto &track : activeTimeline().tracks()) {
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

void PhTimelinePlayer::setTimelineOverride(const PhTimeline *timeline) {
  _timelineOverride = timeline;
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

void PhTimelinePlayer::syncActivationBindings() {
  auto has = [&](const std::string &id) {
    for (const auto &b : _activationBindings)
      if (b.objectId() == id)
        return true;
    return false;
  };
  for (const auto &track : activeTimeline().tracks()) {
    if (track.muted || track.kind != PhTimelineTrackKind::Activation)
      continue;
    for (const auto &clip : track.clips)
      if (!clip.reference.empty() && !has(clip.reference))
        _activationBindings.emplace_back("active", clip.reference);
  }
}

void PhTimelinePlayer::setTransport(const std::string &reference,
                                    PhTransport *transport) {
  if (transport)
    _transports[reference] = transport;
  else
    _transports.erase(reference);
}

PhTransport *PhTimelinePlayer::transport(const std::string &reference) const {
  auto it = _transports.find(reference);
  return it == _transports.end() ? nullptr : it->second;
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
  syncActivationBindings();
  for (auto &b : _bindings)
    b.resolve(scene);
  for (auto &b : _activationBindings)
    b.resolve(scene);
}

void PhTimelinePlayer::dispatchActivation() {
  for (auto &b : _activationBindings) {
    // Active while any non-muted Activation clip referencing it covers _time.
    bool active = false;
    for (const auto &track : activeTimeline().tracks()) {
      if (track.muted || track.kind != PhTimelineTrackKind::Activation)
        continue;
      for (const auto &clip : track.clips)
        if (clip.reference == b.objectId() && clip.activeAt(_time)) {
          active = true;
          break;
        }
      if (active)
        break;
    }
    b.apply(PhVariant(active));
  }
}

void PhTimelinePlayer::dispatchTransports() {
  std::vector<PhTransport *> nowDriven;
  for (const auto &track : activeTimeline().tracks()) {
    if (track.muted)
      continue;
    if (track.kind != PhTimelineTrackKind::Media &&
        track.kind != PhTimelineTrackKind::Audio)
      continue;
    for (const auto &clip : track.clips) {
      if (!clip.activeAt(_time))
        continue;
      PhTransport *t = transport(clip.reference);
      if (!t)
        continue;
      t->setClockMode(PhClockMode::External);
      t->setExternalTime(clip.localTime(_time));
      nowDriven.push_back(t);
    }
  }
  // Pause transports that left their clip this evaluate.
  for (PhTransport *t : _drivenLast)
    if (std::find(nowDriven.begin(), nowDriven.end(), t) == nowDriven.end())
      t->pause();
  _drivenLast = std::move(nowDriven);
}

void PhTimelinePlayer::evaluate(PhScene *scene) {
  resolve(scene);
  for (const auto &sample : activeTimeline().sampleAll(_time)) {
    if (!sample.value.isValid())
      continue;
    if (auto *b = findBinding(sample.path))
      b->apply(sample.value);
  }
  dispatchActivation();
  dispatchTransports();
}
