#pragma once

#include "core/PhColor.hpp"
#include "render/PhBloom.hpp"
#include "render/PhPictureMix.hpp"
#include "render/PhPostEffects.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;

/**
 * @brief Light spilling out of the bright parts of a canvas or a layer
 *
 * On a canvas's node: whatever the canvas shows -- text, shapes, a shader
 * graph, a movie -- glows where it is bright, over the rest of the canvas. On
 * any other layer: only that and what is in it, as one picture
 * (PhGroupLayerComponent), over what is under it.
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

  bool drawsAsOne() const override { return true; }
  // Whether it would change anything.
  bool glows() const;
  // Puts `canvas` with its glow into `target`, both premultiplied and of one
  // format. Opens render passes, so call it outside one. `area` and `at` as in
  // PhBloom::apply.
  bool render(PhGpuCommandBuffer &cb, PhGpuTexture &canvas,
              PhGpuTexture &target, PhPictureMix::Box *area = nullptr,
              PhPictureMix::Corner at = {});
  // Or in two parts, as PhBloom::applyNear.
  bool renderNear(PhGpuCommandBuffer &cb, const PhBloom::Part &canvas,
                  const PhBloom::Part &target, PhPictureMix::Size all,
                  PhBloom::Glow &glow);

protected:
  void onStop() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
