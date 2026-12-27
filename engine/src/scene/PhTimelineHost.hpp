#pragma once

#include "animation/PhTimelinePlayer.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/animation/PhTimelineResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneMeta.hpp"

#include <cstdint>
#include <string>
#include <utility>

/**
 * @brief What a Timeline component is, on any kind of node
 *
 * Plays a multi-track timeline in its scene: drives other objects' reflected
 * properties and conducts the players its clips name. All timing is
 * PhTimelinePlayer's; this is its settings and when it is looked at. The
 * timeline is its own, or that of an asset, which is played instead.
 *
 * A transport provider itself, so a Transport node (or another timeline) can
 * start it.
 *
 * **In a scene that stands still** it can be played too, to try it: a scene
 * that is stopped updates no component, but still asks for content, and that
 * drives it (step()). What it sets is then only shown (PhAnimationPreview).
 */
class PH_API PhTimelineHost : public PhTransportProvider {
public:
  ~PhTimelineHost() override;

  PhTimelinePlayer &player() { return _player; }
  const PhTimelinePlayer &player() const { return _player; }

  // Its own.
  PhTimeline timeline() const { return _player.timeline(); }
  void setTimeline(PhTimeline timeline) {
    _player.setTimeline(std::move(timeline));
  }

  PhRef<PhTimelineResource> timelineResource() const {
    return _timelineRef.shared();
  }
  void setTimelineResource(PhRef<PhTimelineResource> resource);

  bool autoPlay() const { return _autoPlay; }
  void setAutoPlay(bool autoPlay) { _autoPlay = autoPlay; }
  double speed() const { return _player.rate(); }
  void setSpeed(double speed) { _player.setRate(speed); }
  bool loop() const { return _player.loop(); }
  void setLoop(bool loop) { _player.setLoop(loop); }
  // As fast as the music (PhTimelinePlayer::setMusicCount).
  bool followsMusic() const { return _followsMusic; }
  void setFollowsMusic(bool follows);
  bool playing() const { return _player.isPlaying(); }
  double time() const { return _player.time(); }
  void setTime(double time) { _player.setTime(time); }

  void play() { _player.play(); }
  void pause() { _player.pause(); }
  void stop() { _player.stop(); }
  // Get every player ready at `time`, so a play() after it starts at once.
  void cue(double time) { _player.cue(time); }
  // Sample at the current time and apply immediately (a scrub, a test).
  void evaluateNow();

  PhTransport *transport() override { return &_player; }

  // Chase a timecode device (an LTC Reader): its code says where the timeline
  // is, and the timeline plays, parks and locates with it -- its own play and
  // stop are overruled while there is a device. `chaseOffset` is the label at
  // the timeline's beginning; drift up to `chaseTolerance` seconds is let be.
  PhRef<PhSensorSourceResource> chaseDevice() const {
    return _chaseDevice.shared();
  }
  void setChaseDevice(PhRef<PhSensorSourceResource> device);
  const std::string &chaseOffset() const { return _chaseOffset; }
  void setChaseOffset(const std::string &offset);
  double chaseTolerance() const { return _chaseTolerance; }
  void setChaseTolerance(double seconds);
  std::string chaseStatus() const { return _player.chaseStatus(); }

  // Takes down what is done to the properties of its `record` tracks while it
  // plays. What it took is in its timeline once it no longer plays, or records.
  bool recording() const { return _player.recording(); }
  void setRecording(bool recording);

  // The last marker played through, and how many have been.
  std::string lastMarker() const { return _player.lastMarker(); }
  int64_t markerCount() const {
    return static_cast<int64_t>(_player.markerCount());
  }

  // The one in `scene` that `object` is; null when it is none.
  static PhTimelineHost *of(PhObject *object);

protected:
  virtual PhComponent &component() = 0;
  virtual void notifyChanged(std::string_view property) = 0;

  PhScene *scene();
  // Whose component it is is known by now.
  void setUp();
  // Counts on the mix clock (the time of its own where there is no audio).
  void setClock();
  void start();
  void end();
  void update(double deltaTime);
  // One look, in a scene that stands still.
  void step();
  // Leaves the scene as it was before it was tried.
  void endTrial();
  void unload();

private:
  void syncTimelineOverride();
  // What its Music tracks conduct. Not before it plays: one that is only edited
  // keeps its hands off the tempo of everything else.
  void setMusic();
  void applyChase();
  void applyMusic();

  PhTimelinePlayer _player;
  PhRef<PhTimelineResource> _timelineRef;
  bool _autoPlay = true;
  bool _followsMusic = false;
  PhRef<PhSensorSourceResource> _chaseDevice;
  std::string _chaseOffset = "01:00:00:00";
  double _chaseTolerance = 0.1;

  // Tried: as of the last look, by the scene's clock.
  double _moment = 0.0;
  PhPlaybackState _state = PhPlaybackState::Stopped;
};

// The component, on the component base of one kind of node.
template <typename Base>
class PhTimelineHostOf : public Base, public PhTimelineHost {
public:
  PhTimelineHostOf() {
    this->setName("Timeline");
    setUp();
  }

  // Playing while the scene is stopped, it has to be drawn.
  bool hasLiveContent() const override {
    return !this->isStarted() && playing();
  }

protected:
  PhComponent &component() override { return *this; }
  void notifyChanged(std::string_view property) override {
    this->notifyPropertyChanged(property);
  }
  void onLoad() override {
    Base::onLoad();
    setClock();
  }
  void onUnload() override {
    if (!this->isStarted())
      unload();
    Base::onUnload();
  }
  void onStart() override {
    Base::onStart();
    start();
  }
  void onStop() override {
    end();
    Base::onStop();
  }
  void onUpdate(double deltaTime) override {
    Base::onUpdate(deltaTime);
    update(deltaTime);
  }
  void onUpdateContent() override {
    Base::onUpdateContent();
    if (!this->isStarted())
      step();
  }
  void onEnabledChanged(bool enabled) override {
    Base::onEnabledChanged(enabled);
    if (!enabled && !this->isStarted())
      endTrial();
  }
};

// What it has in common, on the type of one kind.
template <typename T> void phRegisterTimelineHost(PhType<T> &type) {
  type.typeMeta(PhMeta::NodePreset, "Timeline")
      .typeMeta(PhMeta::Description,
                "What goes on across a scene: the moves of its objects, and "
                "the sounds, movies and other scenes that play, on one line "
                "of time. For the moves of one thing there is the Animation.")
      .property("timelineResource", &T::timelineResource,
                &T::setTimelineResource)
      .meta(PhMeta::Label, "Timeline Asset")
      .meta(PhMeta::NewAsset, "TimelineResource")
      .meta(PhMeta::Description,
            "A timeline shared as an asset, played instead of its own.")
      .property("timeline", &T::timeline, &T::setTimeline)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "Its tracks, clips and keys, edited in the Timeline panel.")
      .property("autoPlay", &T::autoPlay, &T::setAutoPlay)
      .property("loop", &T::loop, &T::setLoop)
      .property("speed", &T::speed, &T::setSpeed)
      .property("followsMusic", &T::followsMusic, &T::setFollowsMusic)
      .meta(PhMeta::Description,
            "Go as fast as the music: at the tempo the timeline is arranged "
            "to it goes at its speed. One without a tempo does not follow, "
            "nor while it follows a timecode.")
      .readOnlyProperty("playing", &T::playing)
      .property("chaseDevice", &T::chaseDevice, &T::setChaseDevice)
      .meta(PhMeta::Description,
            "A timecode device to follow (an LTC Reader): the timeline plays, "
            "parks and locates with its code instead of its own play and "
            "stop.")
      .property("chaseOffset", &T::chaseOffset, &T::setChaseOffset)
      .meta(PhMeta::Description,
            "The timecode at the timeline's beginning, \"01:00:00:00\".")
      .property("chaseTolerance", &T::chaseTolerance, &T::setChaseTolerance)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Description,
            "Seconds the timeline may be off the code before it is put back "
            "where the code is.")
      .readOnlyProperty("chaseStatus", &T::chaseStatus)
      .meta(PhMeta::Transient)
      .readOnlyProperty("lastMarker", &T::lastMarker)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The last marker the playhead played through.")
      .readOnlyProperty("markerCount", &T::markerCount)
      .meta(PhMeta::Transient)
      .property("recording", &T::recording, &T::setRecording)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Make keys of what is done to the properties of its recording "
            "tracks while it plays.")
      .method("play", &T::play)
      .meta(PhMeta::Description,
            "Works while the scene is stopped, to try it: what it "
            "animates is back when it is stopped.")
      .method("pause", &T::pause)
      .method("stop", &T::stop)
      .method("cue", &T::cue)
      .params({"time"});
}
