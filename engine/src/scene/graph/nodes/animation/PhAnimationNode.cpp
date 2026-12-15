#include "scene/graph/nodes/animation/PhAnimationNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

struct PhAnimationNode::Impl {
  PhAnimationClip clip;
  double localTime = 0.0;
  double speed = 1.0;
  int trackIndex = 0;
  bool autoPlay = true;
  bool playing = false;
  bool pendingSample = false;
  bool pendingFinished = false;
  uint64_t updatedCount = 0;
  uint64_t finishedCount = 0;
  uint64_t lastPlayRevision = 0;
  uint64_t lastStopRevision = 0;
};

PhAnimationNode::PhAnimationNode() : _impl(std::make_unique<Impl>()) {
  setName("Animation");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("play");
  addExecInput("stop");
  addInput("time", "number");
  addOutput("value", "any");
  addOutput("time", "number");
  addOutput("progress", "number");
  addExecOutput("updated");
  addExecOutput("done");
}

PhAnimationNode::~PhAnimationNode() = default;

const PhAnimationClip &PhAnimationNode::clip() const { return _impl->clip; }
PhAnimationClip PhAnimationNode::getClip() const { return _impl->clip; }
void PhAnimationNode::setClip(PhAnimationClip clip) {
  _impl->clip = std::move(clip);
  notifyPropertyChanged("clip");
}

bool PhAnimationNode::autoPlay() const { return _impl->autoPlay; }
void PhAnimationNode::setAutoPlay(bool autoPlay) {
  if (_impl->autoPlay == autoPlay)
    return;
  _impl->autoPlay = autoPlay;
  notifyPropertyChanged("autoPlay");
}

bool PhAnimationNode::loop() const { return _impl->clip.loop(); }
void PhAnimationNode::setLoop(bool loop) {
  if (_impl->clip.loop() == loop)
    return;
  _impl->clip.setLoop(loop);
  notifyPropertyChanged("loop");
}

double PhAnimationNode::speed() const { return _impl->speed; }
void PhAnimationNode::setSpeed(double speed) {
  if (_impl->speed == speed)
    return;
  _impl->speed = speed;
  notifyPropertyChanged("speed");
}

int PhAnimationNode::trackIndex() const { return _impl->trackIndex; }
void PhAnimationNode::setTrackIndex(int index) {
  index = std::max(0, index);
  if (_impl->trackIndex == index)
    return;
  _impl->trackIndex = index;
  notifyPropertyChanged("trackIndex");
}

bool PhAnimationNode::running() const { return _impl->playing; }
double PhAnimationNode::time() const { return _impl->localTime; }

void PhAnimationNode::onStart() {
  _impl->localTime = 0.0;
  _impl->playing = _impl->autoPlay;
  _impl->pendingSample = _impl->autoPlay;
  _impl->pendingFinished = false;
  _impl->updatedCount = 0;
  _impl->finishedCount = 0;
  _impl->lastPlayRevision = 0;
  _impl->lastStopRevision = 0;
}

void PhAnimationNode::onUpdate(double deltaTime) {
  if (!_impl->playing)
    return;
  _impl->localTime += std::max(0.0, deltaTime) * _impl->speed;
  const double dur = _impl->clip.effectiveDuration();
  if (dur > 0.0 && !_impl->clip.loop() && _impl->localTime >= dur) {
    _impl->localTime = dur;
    _impl->playing = false;
    _impl->pendingFinished = true;
  }
  _impl->pendingSample = true;
}

void PhAnimationNode::process() {
  if (auto *play = findInput("play")) {
    const uint64_t rev = play->revision();
    if (rev != 0 && rev != _impl->lastPlayRevision) {
      _impl->lastPlayRevision = rev;
      _impl->localTime = 0.0;
      _impl->playing = true;
      _impl->pendingSample = true;
    }
  }
  if (auto *stop = findInput("stop")) {
    const uint64_t rev = stop->revision();
    if (rev != 0 && rev != _impl->lastStopRevision) {
      _impl->lastStopRevision = rev;
      _impl->playing = false;
    }
  }

  // An external time input overrides the internal playhead.
  auto *timeIn = findInput("time");
  const bool external = timeIn && timeIn->revision() != 0;
  if (!_impl->pendingSample && !external)
    return;

  const double rawTime = external ? timeIn->value().toReal() : _impl->localTime;
  const double dur = _impl->clip.effectiveDuration();
  const double ct = _impl->clip.mapTime(rawTime);

  const auto &tracks = _impl->clip.tracks();
  if (_impl->trackIndex >= 0 &&
      _impl->trackIndex < static_cast<int>(tracks.size())) {
    const auto &track = tracks[static_cast<size_t>(_impl->trackIndex)];
    if (!track.empty())
      if (auto *out = findOutput("value"))
        out->setValue(track.sample(ct));
  }
  if (auto *out = findOutput("time"))
    out->setValue(ct);
  if (auto *out = findOutput("progress"))
    out->setValue(dur > 0.0 ? ct / dur : 0.0);

  if (_impl->pendingSample)
    if (auto *pulse = findOutput("updated"))
      pulse->setValue(++_impl->updatedCount);
  _impl->pendingSample = false;

  if (_impl->pendingFinished)
    if (auto *pulse = findOutput("done"))
      pulse->setValue(++_impl->finishedCount);
  _impl->pendingFinished = false;
}

bool PhAnimationNode::needsGraphTick() const {
  return _impl->playing || _impl->pendingSample || _impl->pendingFinished;
}

PH_REGISTRATION {
  PhType<PhAnimationNode>("AnimationNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Animation")
      .type_meta(PhMeta::LiveOnly, true)
      .property("clip", &PhAnimationNode::getClip, &PhAnimationNode::setClip)
      .property("autoPlay", &PhAnimationNode::autoPlay,
                &PhAnimationNode::setAutoPlay)
      .property("loop", &PhAnimationNode::loop, &PhAnimationNode::setLoop)
      .property("speed", &PhAnimationNode::speed, &PhAnimationNode::setSpeed)
      .property("trackIndex", &PhAnimationNode::trackIndex,
                &PhAnimationNode::setTrackIndex)
      .readonly_property("running", &PhAnimationNode::running)
      .readonly_property("time", &PhAnimationNode::time);
}
