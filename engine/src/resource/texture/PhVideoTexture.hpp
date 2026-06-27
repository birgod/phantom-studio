#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhTexture.hpp"
#include <memory>

class PhMediaPlayer;

/**
 * @brief Texture view of a PhMediaPlayer's video output
 *
 * A thin streaming texture (like PhWebCamTexture) that references an
 * independent PhMediaPlayer and uploads the frame matching the player's master
 * clock on each update(). It owns no decode/clock logic — that lives in the
 * player, so one player can drive several video textures, and audio plays
 * regardless of whether a texture is showing it.
 *
 * Activating this texture activates the referenced player (which starts decode
 * and, if autoPlay is set, playback).
 */
class PH_API PhVideoTexture : public PhTexture {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVideoTexture();
  ~PhVideoTexture() override;

  PhVideoTexture(const PhVideoTexture &) = delete;
  PhVideoTexture &operator=(const PhVideoTexture &) = delete;
  PhVideoTexture(PhVideoTexture &&) = delete;
  PhVideoTexture &operator=(PhVideoTexture &&) = delete;

  // Player reference (refType): serialized by id, edited as an object ref.
  void setPlayer(PhSharedRef<PhMediaPlayer> player);
  PhSharedRef<PhMediaPlayer> getPlayer() const;

  bool loadSource(const std::string &path) override;

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override { return true; }
  std::shared_ptr<PhImage> acquireImage() const override;

protected:
  void onEnable() override;
  void onDisable() override;
};
