#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhTextureResource.hpp"
#include <memory>

class PhMediaPlayerResource;

/**
 * @brief Texture view of a PhMediaPlayerResource's video output
 *
 * A thin streaming texture (like PhWebCamTextureResource) that references an
 * independent PhMediaPlayerResource and uploads the frame matching the player's
 * master clock on each update(). It owns no decode/clock logic — that lives in
 * the player, so one player can drive several video textures, and audio plays
 * regardless of whether a texture is showing it.
 *
 * Activating this texture activates the referenced player (which starts decode
 * and, if autoPlay is set, playback).
 */
class PH_API PhVideoTextureResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVideoTextureResource();
  ~PhVideoTextureResource() override;

  PhVideoTextureResource(const PhVideoTextureResource &) = delete;
  PhVideoTextureResource &operator=(const PhVideoTextureResource &) = delete;
  PhVideoTextureResource(PhVideoTextureResource &&) = delete;
  PhVideoTextureResource &operator=(PhVideoTextureResource &&) = delete;

  // Player reference (refType): serialized by id, edited as an object ref.
  void setPlayer(PhSharedRef<PhMediaPlayerResource> player);
  PhSharedRef<PhMediaPlayerResource> getPlayer() const;

  bool loadSource(const std::string &path) override;

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override { return true; }
  std::shared_ptr<PhImage> acquireImage() const override;

protected:
  void onEnable() override;
  void onDisable() override;
};
