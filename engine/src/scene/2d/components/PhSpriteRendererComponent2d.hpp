#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include <memory>

class PhTextureResource;
class PhGpuCommandBuffer;

class PH_API PhSpriteRendererComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpriteRendererComponent2d();
  ~PhSpriteRendererComponent2d() override;

  PhSpriteRendererComponent2d(const PhSpriteRendererComponent2d &) = delete;
  PhSpriteRendererComponent2d &
  operator=(const PhSpriteRendererComponent2d &) = delete;

  // Texture is a resource reference (refType): serialized by id and edited as
  // an object reference in the inspector, like other resource-backed props.
  void setTexture(PhSharedRef<PhTextureResource> texture);
  PhSharedRef<PhTextureResource> getTexture() const;

  void setTint(const PhColor &tint);
  PhColor getTint() const;

  void setFlipHorizontal(bool flip);
  bool isFlipHorizontal() const;

  void setFlipVertical(bool flip);
  bool isFlipVertical() const;

  void updateTextures() override;
  bool hasLiveContent() const override;
  void render2d(PhGpuCommandBuffer &commandBuffer,
                const PhMatrix4f &orthoProjection) override;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;

private:
  bool ensurePipeline();
  bool ensureDefaultTexture();
};
