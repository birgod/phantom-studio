#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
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
                                   public PhTextureProvider2d {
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

  PhTextureResource *texture() const override;
  bool flipHorizontal() const override;
  bool flipVertical() const override;

  void onUpdateContent() override;
  void onLoad() override;
  void onUnload() override;
};
