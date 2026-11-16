#pragma once

#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

class PhAudioClipResource;
class PhTransport;

/**
 * @brief A sound that is heard from where its node is
 *
 * The 3D counterpart of PhAudioPlayerLayerComponent: the same player, the same
 * transport, with the voice routed through a spatialiser before it reaches the
 * mixer. Direction and distance are worked out here, on the scene's thread,
 * and published as four numbers -- nothing about a node ever reaches the audio
 * thread.
 *
 * There is no scene-wide snapshot to build, which is the payoff of rendering
 * each source on its own: panning is linear, so several sources summed is the
 * same answer as one renderer that knew about all of them.
 */
class PH_API PhAudioSourceComponent3d : public PhComponent3d,
                                        public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioSourceComponent3d();
  ~PhAudioSourceComponent3d() override;

  PhAudioSourceComponent3d(const PhAudioSourceComponent3d &) = delete;
  PhAudioSourceComponent3d &
  operator=(const PhAudioSourceComponent3d &) = delete;

  void setClip(PhRef<PhAudioClipResource> clip);
  PhRef<PhAudioClipResource> getClip() const;

  void setLoop(bool loop);
  bool getLoop() const;
  void setVolume(float volume);
  float getVolume() const;

  // Which mix the sound is placed in (PhAudioMixSettings). Empty = master. The
  // sound is panned across that bus's channels, so a wider bus is a larger
  // ring of speakers.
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

  PhTransport *transport() override;

  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
};
