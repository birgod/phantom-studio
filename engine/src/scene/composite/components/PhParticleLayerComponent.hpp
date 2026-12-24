#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhParticleHost.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"

#include <vector>

// Particles on a canvas (PhParticleHost), sent out from the layer's pivot. They
// move in metres as anywhere else, `pixelsPerUnit` of the canvas's pixels to
// one, so an asset looks the same in a 3D scene and on a canvas.
//
// Born on the asset's shape, or on the picture another layer makes: whatever it
// draws, its children with it, shown or hidden. A source texture fills this
// layer's own rect.
class PH_API PhParticleLayerComponent
    : public PhParticleHost<PhLayerComponent, PhLayer> {
public:
  PhParticleLayerComponent();
  ~PhParticleLayerComponent() override;

  float pixelsPerUnit() const;
  void setPixelsPerUnit(float pixels);

  void renderOffscreen2d(PhGpuCommandBuffer &cb) override;
  bool draws2d() const override { return true; }
  void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho,
                PhGpuTextureFormat colorFormat) override;
  void onRewind() override;
  PhVector2f preferredLayerSize() const override;

private:
  bool drawSource(PhGpuCommandBuffer &cb, PhLayer &source);
  // Those on the same canvas, `toSpace` leading from the scene to the space
  // the particles move in.
  std::vector<PhParticleSystem::Force>
  forces(const Eigen::Matrix4f &toSpace) const;

  float _pixelsPerUnit = 100.0f;
  PhLayerRenderTarget _picture; // of the source
  bool _drawingSource = false;
};
