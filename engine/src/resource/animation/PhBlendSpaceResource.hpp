#pragma once

#include "core/PhRef.hpp"
#include "core/PhSnapshot.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "resource/animation/PhAnimationResource.hpp"

#include <vector>

// One clip of a blend space, and where it is all that is seen.
struct PH_API PhBlendSpacePoint {
  PhRef<PhAnimationClipResource> clip;
  PhVector2f position{0.0f, 0.0f};

  bool operator==(const PhBlendSpacePoint &other) const;
};

/**
 * @brief Clips at places, and what is between them a mix of those around
 *
 * An idle at 0, a walk at 1.4 and a run at 5 make every speed between; a step
 * forward, back, left and right every direction. The Animation that plays it
 * says where in it it is (`blendPosition`). On a line only one of the two
 * numbers is used.
 *
 * They play in step (PhAnimationMix), so each should begin at the same point of
 * its stride.
 */
class PH_API PhBlendSpaceResource : public PhAnimationResource {
public:
  PhBlendSpaceResource();
  ~PhBlendSpaceResource() override;

  std::vector<PhBlendSpacePoint> points() const { return *_points.get(); }
  void setPoints(std::vector<PhBlendSpacePoint> points);

  PhAnimationMix mixAt(const PhVector2f &position) const override;
  std::vector<PhAnimationMix::Clip> allClips() const override;

private:
  PhSnapshot<std::vector<PhBlendSpacePoint>> _points;
};
