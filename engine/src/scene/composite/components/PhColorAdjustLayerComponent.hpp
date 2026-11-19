#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhColorAdjust.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"

#include <memory>

class PhColorLutResource;
class PhMaterial2d;

/**
 * @brief Colour correction for the layer it is on
 *
 * Brightness, contrast, saturation, hue, gamma and per-channel gain, then
 * optionally a lookup table -- applied to whatever the node's texture source
 * shows (a sprite, a movie, a camera, another canvas), before the renderer's
 * tint and the node's opacity.
 *
 * **It is the layer's material**, the third of what a renderer gathers from
 * its node (shape, texture, material). So it composes with any texture source
 * and with a warp, and not with the components that bring a material of their
 * own -- text, a vector shape, a solid colour, noise, an edge blend. Those are
 * corrected the way a group is: put them on a canvas and correct the layer
 * that shows it. Matching one projector to another is the same thing, on the
 * canvas source of that projector's mapping canvas.
 *
 * **Neutral settings cost nothing.** With every control at its default and no
 * table, this offers no material and the layer draws as an ordinary sprite,
 * byte for byte.
 *
 * The texture is read as straight alpha, like every texture a layer shows.
 */
class PH_API PhColorAdjustLayerComponent : public PhLayerComponent,
                                           public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhColorAdjustLayerComponent();
  ~PhColorAdjustLayerComponent() override;

  PhColorAdjustLayerComponent(const PhColorAdjustLayerComponent &) = delete;
  PhColorAdjustLayerComponent &
  operator=(const PhColorAdjustLayerComponent &) = delete;

  const PhColorAdjust &getAdjust() const;
  void setAdjust(const PhColorAdjust &adjust);

  // Flat accessors for the property panel, the animation system and a graph's
  // Set Property: the value object is what is stored, these are how it is
  // reached (same shape as PhEdgeBlendLayerComponent).
  float getBrightness() const;
  void setBrightness(float brightness);
  float getContrast() const;
  void setContrast(float contrast);
  float getSaturation() const;
  void setSaturation(float saturation);
  float getHue() const;
  void setHue(float degrees);
  float getGamma() const;
  void setGamma(float gamma);
  PhColor getGain() const;
  void setGain(const PhColor &gain);

  // The table applied after the controls above, and how much of its answer is
  // taken (0 leaves the corrected colour as it is).
  void setLut(PhRef<PhColorLutResource> lut);
  PhRef<PhColorLutResource> getLut() const;
  float getLutAmount() const;
  void setLutAmount(float amount);

  // PhMaterialProvider2d. Null while nothing would change.
  PhMaterial2d *material() const override;

  void onUpdateContent() override;
};
