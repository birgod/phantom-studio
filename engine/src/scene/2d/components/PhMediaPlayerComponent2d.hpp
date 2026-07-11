#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include "PhTextureProvider2d.hpp"
#include "PhTransportProvider.hpp"
#include <memory>

class PhMediaSourceResource;
class PhMediaPlayer;
class PhTextureResource;
class PhTransport;

/**
 * @brief Scene media player: owns a PhMediaPlayer, exposes its frame as a source
 *
 * Places a playback of a media file in a 2D scene. Owns the player (one per
 * component) and references a PhMediaSourceResource (the shared data). A pure
 * content source (PhImageSource2d): it uploads the player's current frame to a
 * texture but does not draw — add a renderer (PhImageRenderer2d / warp / mask)
 * on the same node to show it. Exposes transport + mute.
 */
class PH_API PhMediaPlayerComponent2d : public PhComponent2d,
                                        public PhTextureProvider2d,
                                        public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMediaPlayerComponent2d();
  ~PhMediaPlayerComponent2d() override;

  PhMediaPlayerComponent2d(const PhMediaPlayerComponent2d &) = delete;
  PhMediaPlayerComponent2d &
  operator=(const PhMediaPlayerComponent2d &) = delete;

  void setSource(PhSharedRef<PhMediaSourceResource> source);
  PhSharedRef<PhMediaSourceResource> getSource() const;

  // The owned playback core (transport / frame access).
  PhMediaPlayer &player();
  const PhMediaPlayer &player() const;

  void setLoop(bool loop);
  bool getLoop() const;
  void setVolume(float volume);
  float getVolume() const;
  void setMute(bool mute);
  bool getMute() const;
  void setPlaying(bool playing);
  bool isPlaying() const;
  void setPlayOnStart(bool playOnStart);
  bool getPlayOnStart() const;
  void setFlipHorizontal(bool flip);
  void setFlipVertical(bool flip);
  double duration() const;

  void play();
  void pause();
  void stop();
  void seek(double seconds);

  // PhTextureProvider2d: the live texture holding the player's current frame.
  PhTextureResource *texture() const override;
  bool flipHorizontal() const override;
  bool flipVertical() const override;

  // PhTransportProvider: the owned player, so a timeline can conduct it.
  PhTransport *transport() override;

  void updateTextures() override;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
