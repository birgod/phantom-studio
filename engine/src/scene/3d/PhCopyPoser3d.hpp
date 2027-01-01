#pragma once

#include "animation/PhAnimationMix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhCopyPoses.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

struct PhMeshCopy;

// A clip as the copies of a model go through it (PhPoseBaker3d).
struct PhPosedClip {
  bool isThere = true;
  double length = 0.0; // seconds
  // How fast the model goes forward in it, in metres a second as large as the
  // model is; that is taken out of it, so that it stays where it is. 0 for one
  // that walks on the spot.
  float speed = 0.0f;
};

/**
 * @brief What has the copies of the Mesh Copies beside it each play animation
 *
 * A component that is one says what each plays at a moment. The Mesh Copies
 * find it there, take what is animated from the models they copy, and bend each
 * copy by it. One that moves them, too, says where they stand.
 */
class PH_API PhCopyPoser3d {
public:
  virtual ~PhCopyPoser3d();

  using Clip = PhAnimationMix::Clip;
  struct Named {
    std::string name; // the asset's
    Clip clip;
  };
  // Which clips the copies of a model play that has these of its own, null for
  // one that is missing in its place; none at all leaves them as they are.
  virtual std::vector<Clip>
  clipsFor(const std::vector<Named> &ofTheModel) const = 0;
  // What one of them plays now, by its number among all the copies there are.
  virtual PhPoseMix mixOf(uint32_t number,
                          std::span<const PhPosedClip> clips) const = 0;
  // Where they all are, in the world; null for where they stand. Another list
  // whenever they moved.
  virtual std::shared_ptr<const std::vector<PhMeshCopy>> moved() const {
    return nullptr;
  }
};
