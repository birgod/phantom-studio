#include "scene/PhTimelineHost.hpp"

#include "PhEngine.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/PhMusicalTransport.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "scene/PhAnimationPreview.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhTimecodeChase.hpp"
#include "scene/PhTimelineRecording.hpp"

#include <algorithm>
#include <memory>

PhTimelineHost::~PhTimelineHost() = default;

PhTimelineHost *PhTimelineHost::of(PhObject *object) {
  return dynamic_cast<PhTimelineHost *>(object);
}

PhScene *PhTimelineHost::scene() {
  const PhSceneNode *node = component().ownerNode();
  return node ? node->scene() : nullptr;
}

void PhTimelineHost::setUp() {
  _player.setWrite(
      [this](const PhAnimationBinding &binding, const PhVariant &value) {
        if (PhScene *in = scene();
            in && in->sceneState() == PhScene::SceneState::Stopped)
          in->animationPreview().put(binding, value);
        else
          binding.apply(value);
      });
}

void PhTimelineHost::setClock() {
  auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!audio)
    return;
  _player.setClock([this, audio] {
    // It runs once somebody asks for the output, which nobody has where
    // nothing is heard: a timeline of lamps and moves goes on all the same.
    if (const double time = audio->mixTime();
        time > 0.0 || !(_player.isPlaying() || _player.chasing()))
      return time;
    audio->outputDevice();
    return audio->mixTime();
  });
}

void PhTimelineHost::setMusic() {
  if (auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>())
    _player.setMusic(std::make_shared<PhMusicalTransport>(audio->music()));
}

void PhTimelineHost::setTimelineResource(PhRef<PhTimelineResource> resource) {
  if (_timelineRef.shared() == resource.shared())
    return;
  _timelineRef = resource.shared();
  syncTimelineOverride();
  notifyChanged("timelineResource");
}

void PhTimelineHost::syncTimelineOverride() {
  if (auto *resource = _timelineRef.get()) {
    if (!resource->isLoaded())
      resource->load();
    _player.setTimelineOverride(resource->timeline());
  } else {
    _player.setTimelineOverride(nullptr);
  }
}

void PhTimelineHost::setChaseDevice(PhRef<PhSensorSourceResource> device) {
  if (_chaseDevice.shared() == device.shared())
    return;
  _chaseDevice = device.shared();
  applyChase();
  notifyChanged("chaseDevice");
}

void PhTimelineHost::setChaseOffset(const std::string &offset) {
  if (_chaseOffset == offset)
    return;
  _chaseOffset = offset;
  notifyChanged("chaseOffset");
}

void PhTimelineHost::setChaseTolerance(double seconds) {
  seconds = std::clamp(seconds, 0.001, 10.0);
  if (_chaseTolerance == seconds)
    return;
  _chaseTolerance = seconds;
  applyChase();
  notifyChanged("chaseTolerance");
}

void PhTimelineHost::setFollowsMusic(bool follows) {
  if (_followsMusic == follows)
    return;
  _followsMusic = follows;
  applyMusic();
  notifyChanged("followsMusic");
}

void PhTimelineHost::applyMusic() {
  auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!_followsMusic || !audio) {
    _player.setMusicCount(nullptr);
    return;
  }
  _player.setMusicCount(
      [audio](double time) { return audio->music().counted(time); });
}

void PhTimelineHost::applyChase() {
  if (!_chaseDevice.get()) {
    _player.setChase(nullptr);
    return;
  }
  _player.setChase(
      [this] { return phTimecodeChase(_chaseDevice.get(), _chaseOffset); },
      _chaseTolerance);
}

void PhTimelineHost::setRecording(bool recording) {
  if (_player.recording() == recording)
    return;
  _player.setRecording(recording);
  phKeepRecorded(component(), scene(), _player);
  notifyChanged("recording");
}

void PhTimelineHost::evaluateNow() {
  syncTimelineOverride();
  PhScene *in = scene();
  if (!in)
    return;
  if (in->sceneState() != PhScene::SceneState::Stopped) {
    _player.evaluate(in);
    return;
  }
  in->animationPreview().show(component(), [&] {
    // The timelines it plays set nothing again unless they are cued again.
    if (!_player.isPlaying())
      _player.cue(_player.time());
    _player.passAnew();
    _player.evaluate(in);
  });
}

// ── In a scene that runs ────────────────────────────────────────────────────

void PhTimelineHost::start() {
  syncTimelineOverride();
  // From where it is, as it is set to: not because it was being tried.
  endTrial();
  setClock();
  setMusic();
  applyMusic();
  applyChase();
  // One that another timeline plays does nothing until that one says so.
  if (!_player.chasing() && PhTimelinePlayer::isConducted(scene(), _player))
    _player.rest();
  else if (_autoPlay && !_player.chasing())
    _player.playWithScene();
}

void PhTimelineHost::end() {
  _player.stop();
  setRecording(false);
}

void PhTimelineHost::update(double deltaTime) {
  PhScene *in = scene();
  if (!in)
    return;
  // An edit of the asset makes another timeline of it.
  syncTimelineOverride();
  _player.advance(deltaTime);
  _player.evaluate(in);
  if (!_player.isPlaying())
    phKeepRecorded(component(), in, _player);
}

// ── Tried in one that stands still ──────────────────────────────────────────

void PhTimelineHost::step() {
  PhScene *in = scene();
  if (!in)
    return;
  syncTimelineOverride();
  const double moment = in->contentTime();
  const double passed = moment - std::exchange(_moment, moment);
  const PhPlaybackState before = std::exchange(_state, _player.playbackState());
  if (before != PhPlaybackState::Playing) {
    // Standing still it sets nothing, and what it moves is anyone's.
    if (!_player.isPlaying()) {
      if (before != _state && _state == PhPlaybackState::Stopped)
        endTrial();
      return;
    }
    setMusic();
    _player.passAnew();
  } else {
    _player.advance(std::max(passed, 0.0));
  }
  if (_player.isPlaying())
    in->animationPreview().begin(component());
  // Once more after it was paused, for its players and what it recorded.
  _player.evaluate(in);
  // Links are brought together before this, by what was there then.
  in->settleLinks();
  _state = _player.playbackState();
  if (_state != PhPlaybackState::Playing)
    phKeepRecorded(component(), in, _player);
  if (_state == PhPlaybackState::Stopped)
    endTrial();
}

void PhTimelineHost::endTrial() {
  if (_player.isPlaying())
    _player.pause();
  _state = _player.playbackState();
  if (PhScene *in = scene();
      in && in->animationPreview().shown() == &component())
    in->animationPreview().end();
}

void PhTimelineHost::unload() {
  if (_player.isPlaying())
    _player.stop();
  endTrial();
}
