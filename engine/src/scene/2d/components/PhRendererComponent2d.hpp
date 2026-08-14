#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhMatrix.hpp"
#include <memory>

class PhGpuCommandBuffer;

/**
 * @brief The 2D renderer: draws a shape with a material and a texture
 *
 * The single drawable of the source/renderer split (2D analog of a mesh
 * renderer). Each frame it gathers three aspects from sibling components on the
 * same node and draws:
 *   - shape   from a PhShapeProvider2d   (warp / mask), else a unit rect
 *   - texture from a PhTextureProvider2d (sprite / media)
 *   - material from a PhMaterialProvider2d (mask), else the default sprite material
 * So content composes: media (texture) + warp (shape) draws warped video; mask
 * supplies its own shape + shader. Pipelines are cached per (shader × layout).
 */
class PH_API PhRendererComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRendererComponent2d();
  ~PhRendererComponent2d() override;

  PhRendererComponent2d(const PhRendererComponent2d &) = delete;
  PhRendererComponent2d &operator=(const PhRendererComponent2d &) = delete;

  // Tint applies to the default sprite material (a material provider supplies
  // its own shader). Flip comes from the texture source (PhTextureProvider2d).
  void setTint(const PhColor &tint);
  PhColor getTint() const;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;
  void onStop() override;
};
