#pragma once

#include <PhRef.hpp>
#include <PhTextureResource.hpp>
#include <memory>

class PhImage;
class PhNdiSourceResource;

// Presents a received NDI stream as a live texture. Capture ownership stays
// with the source resource, so a graph node and a material can watch the same
// stream without either owning it -- the same split as the webcam.
class PhNdiTextureResource : public PhTextureResource {
public:
  PhNdiTextureResource();
  ~PhNdiTextureResource() override;

  PhNdiTextureResource(const PhNdiTextureResource &) = delete;
  PhNdiTextureResource &operator=(const PhNdiTextureResource &) = delete;

  void setSource(PhSharedRef<PhNdiSourceResource> source);
  PhSharedRef<PhNdiSourceResource> getSource() const;

  std::shared_ptr<const PhImage> acquireImage() const override;

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override { return true; }

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
