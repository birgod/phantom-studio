#pragma once

#include "animation/PhAnimationClip.hpp"
#include "core/PhSnapshot.hpp"
#include "reflection/PhApi.hpp"
#include "resource/animation/PhAnimationResource.hpp"

#include <memory>

/**
 * @brief How things move, as an asset
 *
 * A clip names what it moves relative to the node that plays it
 * (PhAnimationBinding), so any number of nodes can play one. Made in a project
 * it is an .anim file; one that came with a model is a part of the model, made
 * again from its file each time.
 *
 * What it holds is replaced whole and never changed in place: scenes on their
 * own threads play it while it is edited, and a player sees that it was by the
 * clip being another one.
 */
class PH_API PhAnimationClipResource : public PhAnimationResource {
public:
  PhAnimationClipResource();

  // Never null.
  std::shared_ptr<const PhAnimationClip> clip() const { return _clip.get(); }
  void setClip(PhAnimationClip clip);

  PhAnimationMix mixAt(const PhVector2f &) const override { return clip(); }
  std::vector<PhAnimationMix::Clip> allClips() const override {
    return {clip()};
  }

  std::vector<PhAnimationTrack> tracks() const { return clip()->tracks(); }
  void setTracks(std::vector<PhAnimationTrack> tracks);
  double duration() const { return clip()->duration(); }
  void setDuration(double seconds);
  double length() const { return clip()->effectiveDuration(); }
  PhFrameRate frameRate() const { return clip()->frameRate(); }
  void setFrameRate(PhFrameRate rate);
  bool loop() const { return clip()->loop(); }
  void setLoop(bool loop);

private:
  template <typename Edit> void edit(const char *property, Edit &&change);

  PhSnapshot<PhAnimationClip> _clip;
};
