#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPostEffects.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>
#include <vector>

class PhLayerRenderTarget;

/**
 * @brief Light spilling out of the bright parts of a canvas
 *
 * On a canvas's node: whatever the canvas shows -- text, shapes, a shader
 * graph, a movie -- glows where it is bright, over the rest of the canvas. To
 * have only some of it glow, give that a canvas of its own.
 *
 * It is a 3D scene's bloom (PhBloom), and works in linear light whatever the
 * canvas holds. In an SDR canvas nothing is brighter than white, which is why
 * the threshold starts below it.
 */
class PH_API PhGlowLayerComponent : public PhLayerComponent {
public:
  PhGlowLayerComponent();
  ~PhGlowLayerComponent() override;

  void setIntensity(float intensity);
  float intensity() const;
  void setThreshold(float threshold);
  float threshold() const;
  void setSoftKnee(float softKnee);
  float softKnee() const;
  void setRadius(float radius);
  float radius() const;
  void setTint(const PhColor &tint);
  PhColor tint() const;

  // Whether it would change anything.
  bool glows() const;
  // Draws `nodes` in `frame`'s space, as target.render() would, and puts them
  // with their glow into `target`, which has been ensure()d over `background`.
  bool render(PhGpuCommandBuffer &cb, const PhLayer &frame,
              const std::vector<PhLayer *> &nodes, const PhColor &background,
              PhLayerRenderTarget &target);

protected:
  void onStop() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
