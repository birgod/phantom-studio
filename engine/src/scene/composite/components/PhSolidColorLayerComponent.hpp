#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"

#include <memory>

class PhMaterial2d;

/**
 * @brief A layer of one flat colour
 *
 * Fills the node's shape with `color`, times the renderer's tint. A black
 * backing behind a keyed source, a white field for checking a projector's
 * uniformity, a colour wash set to Multiply -- all things a surface wants
 * without first making an image of one colour.
 *
 * It supplies the material rather than a texture, so it composes with a warp
 * like any other layer and ignores whatever texture a neighbour offers.
 */
class PH_API PhSolidColorLayerComponent : public PhLayerComponent,
                                          public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSolidColorLayerComponent();
  ~PhSolidColorLayerComponent() override;

  PhSolidColorLayerComponent(const PhSolidColorLayerComponent &) = delete;
  PhSolidColorLayerComponent &
  operator=(const PhSolidColorLayerComponent &) = delete;

  PhColor getColor() const;
  void setColor(const PhColor &color);

  // PhMaterialProvider2d.
  PhMaterial2d *material() const override;
};
