#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <vector>

class PhMaterial3dResource;
class PhGpuCommandBuffer;
class PhMesh3dResource;
class PhMeshRendererComponent3d;
struct PhPlacedMesh3d;

// Collects compatible opaque PBR renderers and emits one instanced draw per
// mesh/material group. Unsupported renderers simply keep their normal path.
class PH_API PhMeshRenderBatch3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMeshRenderBatch3d();
  ~PhMeshRenderBatch3d();

  bool add(PhMeshRendererComponent3d &renderer,
           const PhRender3dContext &context);
  // The same of one that is known already.
  bool add(const PhPlacedMesh3d &placed, const PhRender3dContext &context);
  void flush(const PhRender3dContext &context);

  // Draws one that blends, at once, as which comes first is what is seen.
  // After one with the same material only what is its own is bound; false,
  // with nothing drawn, for one that has to draw itself.
  bool drawNow(const PhPlacedMesh3d &placed, const PhRender3dContext &context);
  // Something else was drawn since.
  void forget();
};

// The same for a depth map, a light's or a view's: draws what renderDepth3d()
// does of each, those of one shape together.
class PH_API PhMeshDepthBatch3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMeshDepthBatch3d();
  ~PhMeshDepthBatch3d();

  // False, with nothing drawn, for one that has to draw itself. ⚠️ Whether it
  // casts a shadow is not asked.
  bool add(const PhPlacedMesh3d &placed, const PhDepthRender3dContext &context);
  void flush(const PhDepthRender3dContext &context);
};

class PH_API PhMeshRendererComponent3d : public PhComponent3d {
private:
  friend class PhMeshRenderBatch3d;
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMeshRendererComponent3d();
  ~PhMeshRendererComponent3d() override;

  PhMeshRendererComponent3d(const PhMeshRendererComponent3d &) = delete;
  PhMeshRendererComponent3d &
  operator=(const PhMeshRendererComponent3d &) = delete;
  PhMeshRendererComponent3d(PhMeshRendererComponent3d &&) = delete;
  PhMeshRendererComponent3d &operator=(PhMeshRendererComponent3d &&) = delete;

  void
  setMaterials(std::vector<std::shared_ptr<PhMaterial3dResource>> materials);
  std::vector<std::shared_ptr<PhMaterial3dResource>> materials() const;
  void setMaterialAt(uint32_t slotIndex,
                     std::shared_ptr<PhMaterial3dResource> material);
  std::shared_ptr<PhMaterial3dResource> getMaterialAt(uint32_t slotIndex) const;
  // Draws `material` in slot `slotIndex`'s place until it is set back to
  // null: a material changed for this renderer alone (an expression tinting
  // a face) while the one saved, often shared, stays as it is. Never saved.
  void setLiveMaterialAt(uint32_t slotIndex,
                         std::shared_ptr<PhMaterial3dResource> material);
  std::shared_ptr<PhMaterial3dResource>
  getLiveMaterialAt(uint32_t slotIndex) const;
  // By slot, the ones that draw: those, or else its own.
  void
  drawnMaterials(std::vector<std::shared_ptr<PhMaterial3dResource>> &out) const;

  // Without a material only its shadow would be seen: it starts with the plain
  // one (PhPbrMaterial3dResource::plain).
  void onMadeNew() override;

  void render3d(const PhRender3dContext &context) override;
  bool drawsInPass(PhRender3dPass pass) const override;
  // Its transparent materials' lowest renderOrder.
  int transparentOrder() const override;
  bool readsSceneDepth() const override;
  bool readsSceneColor() const override;
  bool replacesWhatIsBehind() const override;
  bool scattersLight() const override;
  // A material showing a live texture (a video, a canvas's render texture)
  // changes with no change to this scene, so the scene has to keep redrawing.
  bool hasLiveContent() const override;
  // The other half: takes those textures' new frames, once per step.
  void onUpdateContent() override;
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  bool isMarkedSeenThrough() const override { return true; }
  bool takeMotion3d(PhGpuCommandBuffer &commandBuffer, double time,
                    double previousTime) override;
  void renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                      const PhMotionView &view) override;
  uint64_t depthSignature() const override;
  // Only where a material moves the vertices off the mesh.
  PhAABB worldBounds() const override;
  PhAABB drawnBounds() const override;
  size_t depthTriangles() const override;

  void setCastShadows(bool castShadows);
  bool castShadows() const;

  void setReceiveShadows(bool receiveShadows);
  bool receiveShadows() const;

  // How dark the shadows it receives are: 0 is as if there were none.
  void setShadowStrength(float strength);
  float shadowStrength() const;
  // The same, and 0 where it receives none.
  float shadowStrengthTaken() const;

  void setReceiveProjectors(bool receiveProjectors);
  bool receiveProjectors() const;

protected:
  void onStart() override;
  void onStop() override;
};
