#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include <memory>

class PhMediaSourceResource;
class PhMediaPlayer;
class PhGpuCommandBuffer;

/**
 * @brief Scene media player: owns a PhMediaPlayer, references a media source
 *
 * Places a playback of a media file in a 2D scene. Owns the player (one per
 * component) and references a PhMediaSourceResource (the shared data), so each
 * component plays the file independently. Drives the player with the scene
 * lifecycle (play on start, stop on stop) and exposes transport + mute. For
 * on-screen video, point a PhVideoTextureResource at the same source; this
 * component is the placed player (audio + transport + frame access).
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

  // Drawable: presents the player's current frame and draws it as a quad on the
  // node, so a placed media player shows its video without a separate texture.
  void updateTextures() override;
  bool hasLiveContent() const override;
  void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;

private:
  bool ensurePipeline();
};
