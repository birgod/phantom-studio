#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include "PhTransportProvider.hpp"
#include <memory>
#include <string>

class PhAudioClipResource;
class PhTransport;

/**
 * @brief Scene audio player: owns a PhAudioPlayer, references a clip
 *
 * Places a playback of an audio clip in a scene. Owns the player (one per
 * component) and references a PhAudioClipResource (the shared data), so each
 * component plays the clip independently. Drives the player with the scene
 * lifecycle (play on start, stop on stop) and exposes transport + mute.
 */
class PH_API PhAudioPlayerComponent2d : public PhComponent2d,
                                        public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioPlayerComponent2d();
  ~PhAudioPlayerComponent2d() override;

  PhAudioPlayerComponent2d(const PhAudioPlayerComponent2d &) = delete;
  PhAudioPlayerComponent2d &
  operator=(const PhAudioPlayerComponent2d &) = delete;

  void setClip(PhSharedRef<PhAudioClipResource> clip);
  PhSharedRef<PhAudioClipResource> getClip() const;

  void setLoop(bool loop);
  bool getLoop() const;
  void setVolume(float volume);
  float getVolume() const;

  // Which mix the clip is heard on (PhAudioMixSettings). Empty = master.
  void setBus(const std::string &bus);
  const std::string &getBus() const;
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

  void onActiveInHierarchyChanged(bool active) override;
  void onRewind() override;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
