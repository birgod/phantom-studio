#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMaterial2d.hpp"
#include "scene/composite/PhLayerComponent.hpp"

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
 *   - material from a PhMaterialProvider2d (mask / edge blend), else the
 *     default sprite material
 * So content composes: media (texture) + warp (shape) draws warped video; mask
 * supplies its own shape + shader. Pipelines are cached per
 * (shader × layout × blend).
 */
class PH_API PhRendererLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // The authored blend lives here rather than on PhMaterial2d because 2D
  // materials are stateless shader selectors shared between nodes (3D differs:
  // there the material is an asset, so PhMaterial3dResource owns its blend
  // mode). A material that only makes sense under one blend says so itself and
  // that wins -- see PhMaterial2d::requiredBlendMode.
  using BlendMode = PhBlendMode2d;

  PhRendererLayerComponent();
  ~PhRendererLayerComponent() override;

  PhRendererLayerComponent(const PhRendererLayerComponent &) = delete;
  PhRendererLayerComponent &
  operator=(const PhRendererLayerComponent &) = delete;

  // Tint applies to the default sprite material (a material provider supplies
  // its own shader). Flip comes from the texture source (PhTextureProvider2d).
  void setTint(const PhColor &tint);
  PhColor tint() const;

  void setBlendMode(BlendMode mode);
  BlendMode blendMode() const;

  // A new layer fills its parent. A layer exists to put something on the
  // surface it is on, so covering that surface is the state most edits start
  // from -- and a layer that came up at some unrelated size would have to be
  // fixed before it could be judged.
  //
  // Once content arrives it takes the content's size instead: a picture wants
  // to be seen at its own resolution before anyone decides to scale it.
  // Refitting happens only when the content's size *changes*, so a size chosen
  // by hand afterwards survives every frame that follows.
  PhVector2f preferredLayerSize() const override;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void upload2d(PhGpuUploads &uploads) override;
  bool drawPaths2d(PhVectorCanvas2d &canvas,
                   const PhMatrix4f &toPixels) override;
  std::optional<PhRectf> drawnWithin2d(const PhMatrix4f &toPixels) override;
  bool draws2d() const override { return true; }
  bool drawsBesidePaths2d() const override { return true; }
  bool wantsStencil2d() override;
  void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho,
                PhGpuTextureFormat colorFormat) override;
  void onStop() override;
};
