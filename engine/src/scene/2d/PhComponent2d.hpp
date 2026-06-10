#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp" // PhGpuSampleCount
#include "PhMatrix.hpp"
#include "PhSceneObject.hpp"
#include <memory>

class PhNode2d;
class PhGpuCommandBuffer;

// MSAA sample count for the 2D canvas render pass. The canvas render target and
// every drawable component pipeline must use this value so they match.
inline constexpr PhGpuSampleCount kScene2dSampleCount = PhGpuSampleCount::Count4;

class PH_API PhComponent2d : public PhSceneObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhComponent2d();
  ~PhComponent2d() override;

  PhComponent2d(const PhComponent2d &) = delete;
  PhComponent2d &operator=(const PhComponent2d &) = delete;
  PhComponent2d(PhComponent2d &&) = delete;
  PhComponent2d &operator=(PhComponent2d &&) = delete;

  PhNode2d *getNode() const;
  void setNode(PhNode2d *node);

  void setFlag(PhComponentFlag flag, bool enabled = true);
  bool hasFlag(PhComponentFlag flag) const;

  // Drawable components (sprite, text, ...) override these. The scene drives
  // every component through this interface, so it needs no per-type knowledge.
  virtual void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) {}
  virtual void updateTextures() {}
};
