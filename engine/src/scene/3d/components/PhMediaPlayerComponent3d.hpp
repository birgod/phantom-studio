#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhRef.hpp"
#include "PhTransportProvider.hpp"
#include <memory>

class PhMediaSourceResource;
class PhMediaPlayer;
class PhTransport;

/**
 * @brief Scene media player: owns a PhMediaPlayer, references a media source
 *
 * The 3D counterpart of PhMediaPlayerComponent2d. Owns the player (one per
 * component) and references a PhMediaSourceResource (the shared data), so each
 * component plays the file independently. Drives the player with the scene
 * lifecycle and exposes transport + mute. For on-screen video, point a
 * PhVideoTextureResource at the same source.
 */
class PH_API PhMediaPlayerComponent3d : public PhComponent3d,
                                        public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMediaPlayerComponent3d();
  ~PhMediaPlayerComponent3d() override;

  PhMediaPlayerComponent3d(const PhMediaPlayerComponent3d &) = delete;
  PhMediaPlayerComponent3d &
  operator=(const PhMediaPlayerComponent3d &) = delete;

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
  double duration() const;

  void play();
  void pause();
  void stop();
  void seek(double seconds);

  // PhTransportProvider: the owned player, so a timeline can conduct it.
  PhTransport *transport() override;

  // Drawable: presents the player's current frame and draws it as a world-space
  // quad (unlit), so a placed media player shows its video in a 3D scene.
  void render3d(const PhRender3dContext &context) override;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;

private:
  bool ensureGpu();
};
