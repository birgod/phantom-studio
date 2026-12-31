#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>

class PhGpuCommandBuffer;
class PhGpuSampler;

/**
 * @brief Many pictures on quads, sent to the GPU at once
 *
 * They are drawn as PhShapeRenderer2d draws PhShape2d::rect() with a
 * PhSpriteMaterial2d, in the order they were added, neighbours of one texture
 * in one draw. That sends each quad by itself when it is first drawn or shows
 * another part of its picture, which takes longer than drawing a hundred.
 */
class PH_API PhSpriteBatch2d {
public:
  struct Sprite {
    // Takes the unit square to clip space.
    PhMatrix4f mvp = PhMatrix4f::Identity();
    PhGpuTexture *texture = nullptr;
    PhGpuSampler *sampler = nullptr;
    // As PhShapeDraw2d's.
    bool flipHorizontal = false;
    bool flipVertical = false;
    PhRectf source{0.0f, 0.0f, 1.0f, 1.0f};
    PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
  };

  PhSpriteBatch2d();
  ~PhSpriteBatch2d();
  PhSpriteBatch2d(const PhSpriteBatch2d &) = delete;
  PhSpriteBatch2d &operator=(const PhSpriteBatch2d &) = delete;

  void clear();
  // One without a texture or a sampler that is there is left out.
  void add(const Sprite &sprite);
  size_t size() const;

  // Once all are added, and before any is drawn. In a pass or out of one.
  bool upload();
  // Those from `first` to before `last`, into the open pass, of that format and
  // that many samples.
  bool draw(PhGpuCommandBuffer &commands, size_t first, size_t last,
            PhGpuTextureFormat format, PhGpuSampleCount samples) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
