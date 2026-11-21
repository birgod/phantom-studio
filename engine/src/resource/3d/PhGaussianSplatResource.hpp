#pragma once

#include "core/PhGaussianSplats.hpp"
#include "math/PhAABB.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhGpuBuffer;

// A Gaussian splatted scene (PhGaussianSplats) as an asset: from a file --
// a 3DGS .ply (told from a .ply of points by its spherical harmonics) or a
// .splat -- or handed over. Drawn by the Gaussian Splat renderer.
class PH_API PhGaussianSplatResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGaussianSplatResource();
  ~PhGaussianSplatResource() override;

  PhGaussianSplatResource(const PhGaussianSplatResource &) = delete;
  PhGaussianSplatResource &operator=(const PhGaussianSplatResource &) = delete;

  // Replaced whole: one already taken stays as it was. From any thread.
  void setSplats(PhGaussianSplats splats);
  std::shared_ptr<const PhGaussianSplats> getSplats() const;

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;
  bool loadSource(const std::string &path) override;
  // Written in the format the extension names (.ply, .splat). False when it
  // cannot be.
  bool saveSource(const std::string &path) const;

  uint32_t getSplatCount() const;
  int getShDegree() const;
  // Around the splats' centres.
  PhAABB getLocalBounds() const;
  // Why the file did not read, when it did not.
  const std::string &getProblem() const;

  // Whether the file at `path` is one of splats (PhMeta::ClaimsFile).
  static bool claimsFile(const std::string &path);

  // What a draw takes, all of one set of splats, held to the end of the
  // draw: the splats laid out for the GPU (64 bytes each: position and
  // opacity, the covariance's six, colour), their spherical harmonics as
  // halves (`shStride` 32-bit words a splat), and their centres, to sort by.
  struct Draw {
    std::shared_ptr<PhGpuBuffer> splats;
    std::shared_ptr<PhGpuBuffer> sh;
    std::shared_ptr<const std::vector<PhVector3f>> centres;
    uint32_t count = 0;
    int shDegree = 0;
    uint32_t shStride = 0;
  };
  // `upload`: put them on the GPU first if they are not. ⚠️ Not inside a
  // frame being recorded (a draw): a large upload's allocation makes the
  // Vulkan backend defragment on its submit, moving the very targets the
  // frame is drawing into. The content phase is the place; a draw passes
  // false and draws nothing until then.
  Draw takeDraw(bool upload = true) const;

  bool loadsInBackground() const override;
  size_t contentBytes() const override;
  bool canReleaseContent() const override;

protected:
  void onLoad() override;
  void onReload() override;
  void onEdited() override;
  void onUnload() override;
};
