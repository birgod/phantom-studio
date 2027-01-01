#pragma once

#include "animation/PhAnimationMix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhCopyPoses.hpp"
#include "scene/3d/PhCopyPoser3d.hpp"

#include <memory>
#include <vector>

class PhNode3d;

// Goes through clips on a model -- a node and all that is under it -- without
// moving anything of it, and keeps where its nodes come to be, for the copies
// of its meshes to bend by.
class PH_API PhPoseBaker3d {
public:
  using Clip = PhAnimationMix::Clip;

  // Where `top` itself is does not matter, how it is turned and sized does.
  // Forward motion is taken out of the clips. Null for one that is missing.
  PhPoseBaker3d(const PhNode3d &top, std::vector<Clip> clips);
  ~PhPoseBaker3d();

  PhPoseBaker3d(const PhPoseBaker3d &) = delete;
  PhPoseBaker3d &operator=(const PhPoseBaker3d &) = delete;

  // Those its own Animation can play, each once; the blend spaces' too.
  static std::vector<PhCopyPoser3d::Named> clipsOn(const PhNode3d &top);

  const std::vector<PhPosedClip> &clips() const;
  // How the mesh on a node of it goes along: bent by its joints where it has a
  // skin, and as one where it has none. Null for one that never moves, or
  // whose joints are elsewhere.
  std::shared_ptr<const PhBakedPoses> bake(const PhNode3d &node) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
