#include "graph/nodes/animation/PhAnimationNode.hpp"

#include "animation/PhAnimationClip.hpp"
#include "asset/PhAssetMeta.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"

#include <algorithm>

struct PhAnimationNode::Impl {
  PhRef<PhAnimationClipResource> clip;
  std::string track;
  double localTime = 0.0;
  double speed = 1.0;
  bool autoPlay = true;
  bool playing = false;
  bool pendingSample = false;
  bool pendingFinished = false;
  uint64_t updatedCount = 0;
  uint64_t finishedCount = 0;
  uint64_t lastPlayRevision = 0;
  uint64_t lastStopRevision = 0;

  // What it plays now; none without a clip.
  std::shared_ptr<const PhAnimationClip> keys() const {
    const auto *resource = clip.get();
    return resource ? resource->clip() : nullptr;
  }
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

PhRef<PhAnimationClipResource> PhAnimationNode::clip() const {
  return _impl->clip;
}
void PhAnimationNode::setClip(PhRef<PhAnimationClipResource> clip) {
  if (_impl->clip.get() == clip.get())
    return;
  _impl->clip = std::move(clip);
  if (auto *resource = _impl->clip.get(); resource && !resource->isLoaded())
    resource->load();
  notifyPropertyChanged("clip");
}

const std::string &PhAnimationNode::track() const { return _impl->track; }
void PhAnimationNode::setTrack(const std::string &path) {
  if (_impl->track == path)
    return;
  _impl->track = path;
  notifyPropertyChanged("track");
}

std::string PhAnimationNode::trackOptions() const {
  std::string options = "\tFirst";
  if (const auto keys = _impl->keys())
    for (const PhAnimationTrack &track : keys->tracks())
      options += "\n" + track.path();
  return options;
}

bool PhAnimationNode::autoPlay() const { return _impl->autoPlay; }
void PhAnimationNode::setAutoPlay(bool autoPlay) {
  if (_impl->autoPlay == autoPlay)
    return;
  _impl->autoPlay = autoPlay;
  notifyPropertyChanged("autoPlay");
}

double PhAnimationNode::speed() const { return _impl->speed; }
void PhAnimationNode::setSpeed(double speed) {
  if (_impl->speed == speed)
    return;
  _impl->speed = speed;
  notifyPropertyChanged("speed");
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
  const auto keys = _impl->keys();
  const double dur = keys ? keys->effectiveDuration() : 0.0;
  if (dur > 0.0 && !keys->loop() && _impl->localTime >= dur) {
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
  const auto keys = _impl->keys();
  const double dur = keys ? keys->effectiveDuration() : 0.0;
  const double ct = keys ? keys->mapTime(rawTime) : 0.0;

  if (keys && !keys->tracks().empty()) {
    const PhAnimationTrack *track = _impl->track.empty()
                                        ? &keys->tracks().front()
                                        : keys->findTrack(_impl->track);
    if (track && !track->empty())
      if (auto *out = findOutput("value"))
        out->setValue(track->sample(ct));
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
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Animation")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "What one track of an animation clip has as it plays, as a "
                "value. To play a clip on nodes, call `playClip` of their "
                "Animation component.")
      .property("clip", &PhAnimationNode::clip, &PhAnimationNode::setClip)
      .meta(PhMeta::NewAsset, "AnimationClipResource")
      .property("track", &PhAnimationNode::track, &PhAnimationNode::setTrack)
      .meta(PhMeta::OptionsMethod, "trackOptions")
      .meta(PhMeta::Description,
            "The one whose value is output, by its path in the clip.")
      .method("trackOptions", &PhAnimationNode::trackOptions)
      .meta(PhMeta::ReadOnly)
      .property("autoPlay", &PhAnimationNode::autoPlay,
                &PhAnimationNode::setAutoPlay)
      .property("speed", &PhAnimationNode::speed, &PhAnimationNode::setSpeed)
      .readOnlyProperty("running", &PhAnimationNode::running)
      .readOnlyProperty("time", &PhAnimationNode::time);
}
