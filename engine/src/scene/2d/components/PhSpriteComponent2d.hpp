#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include "PhTextureCrop2d.hpp"
#include "PhTextureProvider2d.hpp"
#include <memory>

class PhTextureResource;

/**
 * @brief Sprite content source: contributes a texture to the node's renderer
 *
 * The data half of a sprite in the source/renderer split. Holds a texture
 * reference and exposes it via PhTextureProvider2d; add a PhRendererComponent2d
 * (and optionally a warp shape) on the same node to draw it.
 */
class PH_API PhSpriteComponent2d : public PhComponent2d,
                                   public PhTextureProvider2d,
                                   public PhCroppable2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpriteComponent2d();
  ~PhSpriteComponent2d() override;

  PhSpriteComponent2d(const PhSpriteComponent2d &) = delete;
  PhSpriteComponent2d &operator=(const PhSpriteComponent2d &) = delete;

  void setTexture(PhSharedRef<PhTextureResource> texture);
  PhSharedRef<PhTextureResource> getTexture() const;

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
  void onLoad() override;
  void onUnload() override;
};
