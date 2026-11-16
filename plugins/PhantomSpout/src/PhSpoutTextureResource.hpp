#pragma once

#include <resource/texture/PhTextureResource.hpp>

#include <memory>
#include <string>

// A Spout sender as a texture.
//
// A texture rather than a media input (PhMediaResource), unlike NDI: a media
// source hands out frames in CPU memory, and the whole point of Spout is that
// the picture never leaves the GPU. Here what the sender drew is copied on the
// GPU into a texture the engine samples directly (adoptGpuTexture), so a
// sender at 4K costs one GPU copy per frame and no read-back at all.
//
// The cost of that choice is acquireImage(): there are no CPU pixels to hand a
// consumer that processes on the CPU, and it returns null, as a render texture
// does.
class PhSpoutTextureResource : public PhTextureResource {
public:
  PhSpoutTextureResource();
  ~PhSpoutTextureResource() override;

  PhSpoutTextureResource(const PhSpoutTextureResource &) = delete;
  PhSpoutTextureResource &operator=(const PhSpoutTextureResource &) = delete;

  // Empty means Spout's active sender.
  void setSenderName(const std::string &name);
  std::string getSenderName() const;

  // Senders on this computer, for the property panel's dropdown.
  std::string getSenderListStr() const;

  bool isReceiving() const;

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
