#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include <memory>

class PhMediaPlayerResource;

/**
 * @brief Scene transport driver for a PhMediaPlayerResource
 *
 * References a player instance and drives its playback with the scene
 * lifecycle (play on start, stop on stop). Works for audio-only playback on
 * its own; for video, point a PhVideoTextureResource at the same player and put
 * it on a sprite. Owning the player as an instance (one per component) is what
 * makes independent playback of the same source natural.
 */
class PH_API PhMediaPlayerComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMediaPlayerComponent2d();
  ~PhMediaPlayerComponent2d() override;

  PhMediaPlayerComponent2d(const PhMediaPlayerComponent2d &) = delete;
  PhMediaPlayerComponent2d &
  operator=(const PhMediaPlayerComponent2d &) = delete;
  PhMediaPlayerComponent2d(PhMediaPlayerComponent2d &&) = delete;
  PhMediaPlayerComponent2d &operator=(PhMediaPlayerComponent2d &&) = delete;

  void setPlayer(PhSharedRef<PhMediaPlayerResource> player);
  PhSharedRef<PhMediaPlayerResource> getPlayer() const;

  void setPlayOnStart(bool playOnStart);
  bool getPlayOnStart() const;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
