#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhTextureResource.hpp"
#include <memory>

class PhMediaSourceResource;
class PhMediaPlayer;

/**
 * @brief Texture that plays a media source (owns the playback)
 *
 * References a PhMediaSourceResource (the shared file asset) and owns a
 * PhMediaPlayer that decodes it, uploading the frame matching the player's
 * master clock on each update(). The player lives here — not as a separate
 * resource — so each video texture instance plays its source independently, and
 * a sprite/warp/mask reuses it through the normal texture reference.
 *
 * Transport (play / pause / mute / loop) is exposed on the texture and can be
 * driven directly or by a control component that references the texture.
 * Activating this texture opens the player (decode starts; autoPlay begins).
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

  // Source data (refType): serialized by id, edited as an object ref.
  void setSource(PhSharedRef<PhMediaSourceResource> source);
  PhSharedRef<PhMediaSourceResource> getSource() const;

  // The owning playback core (transport / mute), e.g. for a control component.
  PhMediaPlayer &player();
  const PhMediaPlayer &player() const;

  // Authoring transport (reflected; delegates to the player).
  void setLoop(bool loop);
  bool getLoop() const;
  void setAutoPlay(bool autoPlay);
  bool getAutoPlay() const;
  void setVolume(float volume);
  float getVolume() const;
  void setMute(bool mute);
  bool getMute() const;
  void setPlaying(bool playing);
  bool isPlaying() const;
  double duration() const;

  void play();
  void pause();
  void stop();
  void seek(double seconds);

  bool loadSource(const std::string &path) override;

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override { return true; }
  std::shared_ptr<const PhImage> acquireImage() const override;

protected:
  void onEnable() override;
  void onDisable() override;
};
