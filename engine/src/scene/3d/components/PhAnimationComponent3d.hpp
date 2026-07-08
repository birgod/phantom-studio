#pragma once

#include "PhAnimationBinding.hpp"
#include "PhAnimationClip.hpp"
#include "PhAnimationPlayer.hpp"
#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include <string>
#include <vector>

// Plays an animation clip in a 3D scene and drives other objects' reflected
// properties through the shared PhAnimationplayer. A thin host: all timing /
// binding / apply logic lives in PhAnimationPlayer so a 2D/graph host can reuse
// it. Clip is embedded for now; a PhAnimationClipResource reference is added
// later.
class PH_API PhAnimationComponent3d : public PhComponent3d {
public:
  PhAnimationComponent3d();

  PhAnimationPlayer &player() { return _player; }
  const PhAnimationPlayer &player() const { return _player; }

  // Reflected surface (serialization / editor).
  PhAnimationClip getClip() const { return _player.clip(); }
  void setClip(PhAnimationClip clip) { _player.setClip(std::move(clip)); }
  std::vector<PhAnimationBinding> getBindings() const {
    return _player.bindings();
  }
  void setBindings(std::vector<PhAnimationBinding> bindings) {
    _player.setBindings(std::move(bindings));
  }

  bool autoPlay() const { return _autoPlay; }
  void setAutoPlay(bool autoPlay) { _autoPlay = autoPlay; }
  double speed() const { return _player.speed(); }
  void setSpeed(double speed) { _player.setSpeed(speed); }
  bool playing() const { return _player.playing(); }
  double time() const { return _player.time(); }
  void setTime(double time) { _player.setTime(time); }

  // Convenience: bind every track to one target object id.
  std::string targetId() const;
  void setTargetId(const std::string &objectId);

  void play() { _player.play(); }
  void pause() { _player.pause(); }
  void stop() { _player.stop(); }
  // Sample at the current time and apply immediately (editor scrub / tests).
  void evaluateNow();

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;

private:
  PhScene *scene() const;

  PhAnimationPlayer _player;
  bool _autoPlay = true;
};
