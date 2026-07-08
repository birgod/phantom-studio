#pragma once

#include "PhAnimationBinding.hpp"
#include "PhAnimationClip.hpp"
#include "PhAnimationPlayer.hpp"
#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include "PhResourceRef.hpp"
#include "PhSequence.hpp"
#include <string>
#include <vector>

class PhAnimationClipResource;

// Plays an animation clip in a 2D scene. Identical host logic to
// PhAnimationComponent3d over the shared PhAnimationPlayer; only the component
// base differs. Animates any reflected 2D property (position PhVector2f,
// opacity float, color PhColor, ...).
class PH_API PhAnimationComponent2d : public PhComponent2d {
public:
  PhAnimationComponent2d();
  ~PhAnimationComponent2d() override;

  PhAnimationPlayer &player() { return _player; }
  const PhAnimationPlayer &player() const { return _player; }

  PhAnimationClip getClip() const { return _player.clip(); }
  void setClip(PhAnimationClip clip) { _player.setClip(std::move(clip)); }
  std::vector<PhAnimationBinding> getBindings() const {
    return _player.bindings();
  }
  void setBindings(std::vector<PhAnimationBinding> bindings) {
    _player.setBindings(std::move(bindings));
  }

  PhSharedRef<PhAnimationClipResource> clipResource() const;
  void setClipResource(PhSharedRef<PhAnimationClipResource> resource);

  PhSequence getSequence() const { return _player.sequence(); }
  void setSequence(PhSequence sequence) {
    _player.setSequence(std::move(sequence));
  }
  bool useSequence() const { return _player.useSequence(); }
  void setUseSequence(bool useSequence) { _player.setUseSequence(useSequence); }

  bool autoPlay() const { return _autoPlay; }
  void setAutoPlay(bool autoPlay) { _autoPlay = autoPlay; }
  double speed() const { return _player.speed(); }
  void setSpeed(double speed) { _player.setSpeed(speed); }
  bool playing() const { return _player.playing(); }
  double time() const { return _player.time(); }
  void setTime(double time) { _player.setTime(time); }

  std::string targetId() const;
  void setTargetId(const std::string &objectId);

  void play() { _player.play(); }
  void pause() { _player.pause(); }
  void stop() { _player.stop(); }
  void evaluateNow();

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onUpdate(double deltaTime) override;

private:
  PhScene *scene() const;
  void syncClipOverride();

  PhAnimationPlayer _player;
  PhResourceRef<PhAnimationClipResource> _clipRef;
  bool _autoPlay = true;
};
