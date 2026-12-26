#pragma once

#include "animation/PhTimelinePlayer.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhTimelineTrial.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <string>
#include <vector>

class PhSensorSourceResource;
class PhTimelineResource;
class PhScene;

// Plays a multi-track timeline in a 2D scene: drives other objects' reflected
// properties and conducts the players its Audio / Media clips name, through the
// shared PhTimelinePlayer. A thin host: all timing / binding / apply logic
// lives in the player so a 3D/graph host can reuse it. The timeline is
// embedded; an optional PhTimelineResource reference overrides it.
//
// A transport provider itself, so a Transport node (or another timeline) can
// start it.
class PH_API PhTimelineLayerComponent : public PhLayerComponent,
                                        public PhTransportProvider {
public:
  // Out-of-line so the referenced resource is destroyed where its type is
  // complete.
  PhTimelineLayerComponent();
  ~PhTimelineLayerComponent() override;

  PhTimelinePlayer &player() { return _player; }
  const PhTimelinePlayer &player() const { return _player; }

  // Embedded timeline (reflected / editor).
  PhTimeline timeline() const { return _player.timeline(); }
  void setTimeline(PhTimeline timeline) {
    _player.setTimeline(std::move(timeline));
  }

  // Optional shared timeline asset; overrides the embedded timeline when set.
  PhRef<PhTimelineResource> timelineResource() const;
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
  // Sample at the current time and apply immediately (editor scrub / tests).
  void evaluateNow();

  PhTransport *transport() override { return &_player; }

  // Chase a timecode device (an LTC Reader): its code says where the timeline
  // is, and the timeline plays, parks and locates with it -- its own play and
  // stop are overruled while there is a device. `chaseOffset` is the label at
  // the timeline's beginning; drift up to `chaseTolerance` seconds is let be.
  PhRef<PhSensorSourceResource> chaseDevice() const;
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

  // Playing while the scene is stopped (PhTimelineTrial), it has to be drawn.
  bool hasLiveContent() const override;

  // The last marker played through, and how many have been.
  std::string lastMarker() const;
  int64_t markerCount() const {
    return static_cast<int64_t>(_player.markerCount());
  }

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
  void onUpdateContent() override;
  void onEnabledChanged(bool enabled) override;

private:
  PhScene *scene() const;
  void syncTimelineOverride();
  void applyChase();
  void applyMusic();

  PhTimelinePlayer _player;
  PhTimelineTrial _trial;
  PhRef<PhTimelineResource> _timelineRef;
  bool _autoPlay = true;
  bool _followsMusic = false;
  PhRef<PhSensorSourceResource> _chaseDevice;
  std::string _chaseOffset = "01:00:00:00";
  double _chaseTolerance = 0.1;
};
