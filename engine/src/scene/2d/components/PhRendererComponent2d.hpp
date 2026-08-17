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
 *   - material from a PhMaterialProvider2d (mask / edge blend), else the
 *     default sprite material
 * So content composes: media (texture) + warp (shape) draws warped video; mask
 * supplies its own shape + shader. Pipelines are cached per
 * (shader × layout × blend).
 */
class PH_API PhRendererComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // How the drawn result combines with what is already on the canvas. The
  // authored value lives here rather than on PhMaterial2d because 2D materials
  // are stateless shader selectors shared between nodes (3D differs: there the
  // material is an asset, so PhMaterial3dResource owns its blend mode).
  //   Normal   alpha over
  //   Additive light adds up, the way two projectors overlapping on a wall do
  //   Multiply darkens what is under it -- how an edge-blend ramp is applied to
  //            a finished output image
  enum class BlendMode { Normal, Additive, Multiply };

  PhRendererComponent2d();
  ~PhRendererComponent2d() override;

  PhRendererComponent2d(const PhRendererComponent2d &) = delete;
  PhRendererComponent2d &operator=(const PhRendererComponent2d &) = delete;

  // Tint applies to the default sprite material (a material provider supplies
  // its own shader). Flip comes from the texture source (PhTextureProvider2d).
  void setTint(const PhColor &tint);
  PhColor getTint() const;

  void setBlendMode(BlendMode mode);
  BlendMode getBlendMode() const;

  // A new layer fills its parent. A layer exists to put something on the
  // surface it is on, so covering that surface is the state most edits start
  // from -- and a layer that came up at some unrelated size would have to be
  // fixed before it could be judged.
  //
  // Once content arrives it takes the content's size instead: a picture wants
  // to be seen at its own resolution before anyone decides to scale it.
  // Refitting happens only when the content's size *changes*, so a size chosen
  // by hand afterwards survives every frame that follows.
  PhVector2f preferredNodeSize() const override;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;
  void onStop() override;
};
