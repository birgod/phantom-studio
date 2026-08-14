#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhTextureResource.hpp"
#include <memory>

class PhImage;
class PhWebCamResource;

/**
 * @brief Texture presenter for a live webcam resource
 *
 * References a PhWebCamResource and uploads its latest frame to the GPU.
 * Capture ownership stays with the media resource so graph nodes can consume
 * the same webcam without depending on a texture.
 */
class PH_API PhWebCamTextureResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebCamTextureResource();
  ~PhWebCamTextureResource() override;

  PhWebCamTextureResource(const PhWebCamTextureResource &) = delete;
  PhWebCamTextureResource &operator=(const PhWebCamTextureResource &) = delete;
  PhWebCamTextureResource(PhWebCamTextureResource &&) = delete;
  PhWebCamTextureResource &operator=(PhWebCamTextureResource &&) = delete;

  void setWebCam(PhSharedRef<PhWebCamResource> webcam);
  PhSharedRef<PhWebCamResource> getWebCam() const;

  std::shared_ptr<const PhImage> acquireImage() const override;

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override { return true; }

protected:
  void onEnable() override;
  void onDisable() override;
};
