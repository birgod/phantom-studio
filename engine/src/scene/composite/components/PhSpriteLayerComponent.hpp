#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhCroppableLayer.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <memory>

class PhTextureResource;

/**
 * @brief Sprite content source: contributes a texture to the node's renderer
 *
 * The data half of a sprite in the source/renderer split. Holds a texture
 * reference and exposes it via PhTextureProvider2d; add a
 * PhRendererLayerComponent (and optionally a warp shape) on the same node to
 * draw it.
 */
class PH_API PhSpriteLayerComponent : public PhLayerComponent,
                                      public PhTextureProvider2d,
                                      public PhCroppableLayer {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpriteLayerComponent();
  ~PhSpriteLayerComponent() override;

  PhSpriteLayerComponent(const PhSpriteLayerComponent &) = delete;
  PhSpriteLayerComponent &operator=(const PhSpriteLayerComponent &) = delete;

  void setTexture(PhRef<PhTextureResource> texture);
  PhRef<PhTextureResource> getTexture() const;

  void setFlipHorizontal(bool flip);
  void setFlipVertical(bool flip);

  // What is trimmed off each edge of the picture (see PhTextureCrop2d). Only
  // what is drawn: the node keeps its size, so a crop without a matching resize
  // stretches what is left -- keeping the scale is the crop tool's job.
  PhTextureCrop2d getCrop() const override;
  void setCrop(const PhTextureCrop2d &crop) override;
  // Flat accessors for the property panel, one row per edge; the crop value
  // above stays what is stored.
  float getCropLeft() const;
  void setCropLeft(float crop);
  float getCropTop() const;
  void setCropTop(float crop);
  float getCropRight() const;
  void setCropRight(float crop);
  float getCropBottom() const;
  void setCropBottom(float crop);

  PhTextureResource *texture() const override;
  bool flipHorizontal() const override;
  bool flipVertical() const override;
  PhRectf sourceRect() const override;

  void onUpdateContent() override;
};
