#pragma once

#include "PhTexture.hpp"
#include <memory>
#include <string>

class PhImage;

class PH_API PhImageTexture : public PhTexture {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageTexture();
  ~PhImageTexture() override;

  PhImageTexture(const PhImageTexture &) = delete;
  PhImageTexture &operator=(const PhImageTexture &) = delete;
  PhImageTexture(PhImageTexture &&) = delete;
  PhImageTexture &operator=(PhImageTexture &&) = delete;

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
  std::shared_ptr<PhImage> acquireImage() const override { return getImage(); }

protected:
  void onLoad() override;
  void onReload() override;
  void onEnable() override;
};
