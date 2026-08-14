#pragma once

#include "PhTextureResource.hpp"
#include <memory>
#include <string>

class PhImage;

class PH_API PhImageTextureResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageTextureResource();
  ~PhImageTextureResource() override;

  PhImageTextureResource(const PhImageTextureResource &) = delete;
  PhImageTextureResource &operator=(const PhImageTextureResource &) = delete;
  PhImageTextureResource(PhImageTextureResource &&) = delete;
  PhImageTextureResource &operator=(PhImageTextureResource &&) = delete;

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;

  bool loadSource(const std::string &path) override;

  void setImage(std::shared_ptr<PhImage> image);
  std::shared_ptr<PhImage> getImage() const;

  // Thread-safe live push: store a new frame from any thread; the owner thread
  // swaps it in and re-uploads to the GPU during update(). Turns this texture
  // "live" so a scene keeps redrawing while stopped. Used to drive a texture
  // from a node graph (PhImageToTextureNode) or other producers.
  void pushImage(std::shared_ptr<PhImage> image);

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override;
  std::shared_ptr<const PhImage> acquireImage() const override {
    return getImage();
  }

protected:
  void onLoad() override;
  void onReload() override;
  void onEnable() override;
};
