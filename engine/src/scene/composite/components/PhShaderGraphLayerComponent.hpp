#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhLayerShaderComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhMaterial2d;

/**
 * @brief Draws the layer it is on with a layer shader (PhLayerShaderResource)
 *
 * The graph works on whatever the node's texture source shows (a picture, a
 * movie, a camera, a canvas), or makes a picture of its own on a node without
 * one.
 *
 * **It is the layer's material**, like a colour adjustment: one a node, and
 * not beside what brings a material of its own (text, a vector shape). Those
 * are worked on the way a group is, on a canvas: by an effect of the canvas
 * (PhCanvasEffectLayerComponent), or on a layer that shows it.
 *
 * Until the graph has a shader the layer shows its picture as it is, and
 * nothing when it has none.
 */
class PH_API PhShaderGraphLayerComponent : public PhLayerShaderComponent,
                                           public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhShaderGraphLayerComponent();
  ~PhShaderGraphLayerComponent() override;

  PhShaderGraphLayerComponent(const PhShaderGraphLayerComponent &) = delete;
  PhShaderGraphLayerComponent &
  operator=(const PhShaderGraphLayerComponent &) = delete;

  // What the graph draws before the layer (PhShaderGraphProgram::passes).
  void renderOffscreen2d(PhGpuCommandBuffer &cb) override;

  // PhMaterialProvider2d.
  PhMaterial2d *material() const override;

protected:
  void onStop() override;
};
