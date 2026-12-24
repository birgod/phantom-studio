#pragma once

#include "core/PhPlayPace.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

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
class PH_API PhAudioPlayerLayerComponent : public PhLayerComponent,
                                           public PhTransportProvider,
                                           public PhPaced {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void onPaceChanged(const PhPlayPace &pace, const char *property) override;
  const PhTransport *pacedPlayer() const override;

public:
  PhAudioPlayerLayerComponent();
  ~PhAudioPlayerLayerComponent() override;

  PhAudioPlayerLayerComponent(const PhAudioPlayerLayerComponent &) = delete;
  PhAudioPlayerLayerComponent &
  operator=(const PhAudioPlayerLayerComponent &) = delete;

  void setClip(PhRef<PhAudioClipResource> clip);
  PhRef<PhAudioClipResource> clip() const;

  void setLoop(bool loop);
  bool loop() const;
  void setVolume(float volume);
  float volume() const;

  // Which mix the clip is heard on (PhAudioMixSettings). Empty = master.
  void setBus(const std::string &bus);
  const std::string &bus() const;
  void setMute(bool mute);
  bool mute() const;
  void setPlaying(bool playing);
  bool isPlaying() const;
  void setPlayOnStart(bool playOnStart);
  bool playOnStart() const;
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
