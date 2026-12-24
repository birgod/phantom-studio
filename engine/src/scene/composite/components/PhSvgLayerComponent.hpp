#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"

#include <memory>

class PhSvgResource;

// Shows an SVG (PhSvgResource) over its layer, drawn as outlines and not as
// pixels: its edges stay sharp however large the layer is. One with masks,
// blurs or groups faded as one is drawn into a texture first, as large as it is
// seen (up to 8192 pixels). Drawn by the PhRendererLayerComponent beside it,
// with its tint and blend.
class PH_API PhSvgLayerComponent : public PhLayerComponent,
                                   public PhShapeProvider2d,
                                   public PhMaterialProvider2d {
public:
  PhSvgLayerComponent();
  ~PhSvgLayerComponent() override;

  PhSvgLayerComponent(const PhSvgLayerComponent &) = delete;
  PhSvgLayerComponent &operator=(const PhSvgLayerComponent &) = delete;

  PhRef<PhSvgResource> picture() const;
  void setPicture(PhRef<PhSvgResource> picture);

  // One for all shapes, for an icon that comes in black: the renderer's tint
  // can only darken.
  bool singleColor() const;
  void setSingleColor(bool single);
  PhColor color() const;
  void setColor(const PhColor &color);

  // The picture's, once it is known.
  PhVector2f preferredLayerSize() const override;

  const PhShape2d *shape() const override;
  PhMaterial2d *material() const override;

  void onUpdateContent() override;
  void renderOffscreen2d(PhGpuCommandBuffer &cb) override;
  void onUnload() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
