#pragma once

#include <PhRef.hpp>
#include <PhTextureResource.hpp>
#include <memory>

class PhImage;
class PhDeckLinkSourceResource;

// Presents a DeckLink capture as a live texture. Frames arrive BGRA -- the
// card's own order -- and are uploaded as BGRA, so nothing swaps channels on
// the way in.
class PhDeckLinkTextureResource : public PhTextureResource {
public:
  PhDeckLinkTextureResource();
  ~PhDeckLinkTextureResource() override;

  PhDeckLinkTextureResource(const PhDeckLinkTextureResource &) = delete;
  PhDeckLinkTextureResource &
  operator=(const PhDeckLinkTextureResource &) = delete;

  void setSource(PhSharedRef<PhDeckLinkSourceResource> source);
  PhSharedRef<PhDeckLinkSourceResource> getSource() const;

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
