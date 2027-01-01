#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshPlacements.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// Clips as the joints of one mesh go through them, moment by moment: what the
// copies of it bend by. Made once (PhPoseBaker3d), and read by any number of
// them, each at a moment of its own.
struct PH_API PhBakedPoses {
  // A joint at one moment, as shader/copy_poses.comp.hlsl reads it: how it is
  // turned (x y z w), where it is, and what is left of its matrix without
  // those, row by row. Two of them mix so without the limbs getting thinner.
  struct PH_API Joint {
    float turn[4]{0.0f, 0.0f, 0.0f, 1.0f};
    float at[3]{};
    float rest[9]{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};

    static Joint of(const Eigen::Matrix4f &matrix);
  };
  static_assert(sizeof(Joint) == 64);

  // One clip: its frames lie as far apart in time as each other, from its
  // beginning to its end.
  struct Clip {
    uint32_t first = 0;
    uint32_t frames = 1;
    double length = 0.0; // seconds
  };

  uint32_t joints = 0;
  std::vector<Clip> clips;
  std::vector<Joint> frames;     // joint by joint, and then frame by frame
  std::vector<PhMatrix4f> binds; // from the mesh to each joint as bound
  std::vector<PhMesh3d::Influence> influences; // a vertex each
  // From the mesh to the copy it is a part of, where nothing plays.
  PhMatrix4f own = PhMatrix4f::Identity();
  PhAABB bounds; // all the mesh ever reaches, in its own space

  bool isValid() const {
    return joints > 0 && !clips.empty() && !influences.empty() &&
           frames.size() >= joints && binds.size() == joints;
  }
};

// A moment of one of the clips, and how much of a say it has: a copy's pose is
// a mix of four of them, those without a say left out.
struct PhPosePlay {
  uint32_t clip = 0;
  double time = 0.0; // seconds from its beginning; held within the clip
  float weight = 0.0f;
  bool operator==(const PhPosePlay &) const = default;
};
using PhPoseMix = std::array<PhPosePlay, 4>;

// Where the joints of every copy of a mesh are now, worked out on the GPU for
// the draws to bend each copy by (shader/poses.hlsli).
class PH_API PhCopyPoses {
public:
  // More than this many bytes are not made: the copies stay as the mesh is.
  static constexpr uint64_t MostBytes = 512ull << 20;

  PhCopyPoses();
  ~PhCopyPoses();

  PhCopyPoses(const PhCopyPoses &) = delete;
  PhCopyPoses &operator=(const PhCopyPoses &) = delete;

  // Works them out for copies that play these, in the order they are drawn in;
  // outside any render pass, and nothing when they are as they were. Without
  // poses there are none. False when the GPU would not, or for too many.
  bool pose(std::shared_ptr<const PhBakedPoses> poses,
            std::vector<PhPoseMix> mixes);
  void release();

  // Has the draws of `placements` bend them; leaves it as it is without any.
  void bendIn(PhMeshPlacements &placements) const;
  // Another whenever they are others.
  uint64_t version() const;
  const std::shared_ptr<const PhBakedPoses> &poses() const;

  // What takes the mesh of the `i`th of the copies drawn to where it bends
  // them, a joint each: worked out here, for what does not draw it.
  std::vector<Eigen::Matrix4f> paletteOf(uint32_t i) const;
  static std::vector<Eigen::Matrix4f> paletteOf(const PhBakedPoses &poses,
                                                const PhPoseMix &mix);
  const PhPoseMix &mixOf(uint32_t i) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// The mesh bent, each vertex by the joints it follows, on the CPU.
PH_API std::shared_ptr<PhMesh3d>
phBendMesh(const PhMesh3d &mesh,
           std::span<const PhMesh3d::Influence> influences,
           std::span<const Eigen::Matrix4f> palette);
