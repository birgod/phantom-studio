#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include "PhResourceRef.hpp"
#include "PhTimelinePlayer.hpp"
#include "PhTransportProvider.hpp"
#include <string>
#include <vector>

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
class PH_API PhTimelineComponent2d : public PhComponent2d,
                                     public PhTransportProvider {
public:
  // Out-of-line so the PhResourceRef member is destroyed where the resource
  // type is complete.
  PhTimelineComponent2d();
  ~PhTimelineComponent2d() override;

  PhTimelinePlayer &player() { return _player; }
  const PhTimelinePlayer &player() const { return _player; }

  // Embedded timeline (reflected / editor).
  PhTimeline getTimeline() const { return _player.timeline(); }
  void setTimeline(PhTimeline timeline) {
    _player.setTimeline(std::move(timeline));
  }
  std::vector<PhAnimationBinding> getBindings() const {
    return _player.bindings();
  }
  void setBindings(std::vector<PhAnimationBinding> bindings) {
    _player.setBindings(std::move(bindings));
  }

  // Optional shared timeline asset; overrides the embedded timeline when set.
  PhSharedRef<PhTimelineResource> timelineResource() const;
  void setTimelineResource(PhSharedRef<PhTimelineResource> resource);

  // Convenience: bind every track to one target object id.
  std::string targetId() const;
  void setTargetId(const std::string &objectId);

  bool autoPlay() const { return _autoPlay; }
  void setAutoPlay(bool autoPlay) { _autoPlay = autoPlay; }
  double speed() const { return _player.rate(); }
  void setSpeed(double speed) { _player.setRate(speed); }
  bool loop() const { return _player.loop(); }
  void setLoop(bool loop) { _player.setLoop(loop); }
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

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

private:
  PhScene *scene() const;
  void syncTimelineOverride();

  PhTimelinePlayer _player;
  PhResourceRef<PhTimelineResource> _timelineRef;
  bool _autoPlay = true;
};
