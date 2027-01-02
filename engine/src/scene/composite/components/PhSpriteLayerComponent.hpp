#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSpriteSheetHost.hpp"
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
 * draw it. Of a sheet of pictures (PhSpriteSheetHost) it is the one shown.
 */
class PH_API PhSpriteLayerComponent
    : public PhSpriteSheetHost<PhLayerComponent>,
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
  PhRef<PhTextureResource> texture() const;

  void setFlipHorizontal(bool flip);
  void setFlipVertical(bool flip);

  // What is trimmed off each edge of the picture (see PhTextureCrop2d), of a
  // sheet off each of them. Only what is drawn: the node keeps its size, so a
  // crop without a matching resize stretches what is left -- keeping the scale
  // is the crop tool's job.
  PhTextureCrop2d crop() const override;
  void setCrop(const PhTextureCrop2d &crop) override;
  PhRectf uncropped() const override;
  // Flat accessors for the property panel, one row per edge; the crop value
  // above stays what is stored.
  float cropLeft() const;
  void setCropLeft(float crop);
  float cropTop() const;
  void setCropTop(float crop);
  float cropRight() const;
  void setCropRight(float crop);
  float cropBottom() const;
  void setCropBottom(float crop);

  PhTextureResource *providedTexture() const override;
  bool flipHorizontal() const override;
  bool flipVertical() const override;
  PhRectf sourceRect() const override;
  // Less than the node where a sheet's picture had its empty edges trimmed off.
  PhRectf contentRect() const override;
  PhRectf wholeRect() const override;

  void onUpdateContent() override;
  bool isAtRest(Pass pass) const override;

private:
  PhVector2i pictureSize() const; // (0, 0) while there is none
  bool isTrimmed() const;
};
