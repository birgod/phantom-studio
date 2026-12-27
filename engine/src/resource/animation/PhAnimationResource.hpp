#pragma once

#include "animation/PhAnimationMix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <vector>

// What an Animation can play: a clip, or a space of some that it blends between
// (PhBlendSpaceResource). Asked from the thread of the scene that plays it,
// whatever thread edits it.
class PH_API PhAnimationResource : public PhResource {
public:
  PhAnimationResource();
  ~PhAnimationResource() override;

  // What there is to play at `position`, which only a blend space goes by.
  virtual PhAnimationMix mixAt(const PhVector2f &position) const = 0;
  // Every clip that has a say in it somewhere.
  virtual std::vector<PhAnimationMix::Clip> allClips() const = 0;
};
