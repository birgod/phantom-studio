#pragma once

#include "core/PhPlayPace.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <memory>
#include <string>

class PhImage;
class PhResource;

/**
 * @brief Texture that shows a media input: a movie, a stream, a card, or the
 * picture of a device (a webcam, a depth camera)
 *
 * There is one of these rather than one per kind of input because a texture
 * only ever does two things with a source -- ask for the current frame and put
 * it on the GPU -- and neither depends on where the frames come from. What did
 * differ was written on PhMediaResource and PhMediaSource instead, so it is
 * answered once for everyone:
 *
 * - **Who owns the source.** A movie's playhead is built for this texture by
 *   openSource(), so this runs its lifecycle. A camera or a stream is the
 *   resource's shared capture -- every consumer wants the same "now" -- so the
 *   lease on it starts and stops it and this only reads from it.
 * - **What transport means.** loop / volume / playing reach a movie and are
 *   inert on a live input, because a live input has nothing to position.
 *
 * Authored transport lives here, not on the source: the source is created when
 * this texture is enabled and released when it is disabled, so values chosen in
 * the property panel have to outlive it.
 */
class PH_API PhMediaTextureResource : public PhTextureResource,
                                      public PhTransportProvider,
                                      public PhPaced {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void onPaceChanged(const PhPlayPace &pace, const char *property) override;
  const PhTransport *pacedPlayer() const override;

public:
  PhMediaTextureResource();
  ~PhMediaTextureResource() override;

  PhMediaTextureResource(const PhMediaTextureResource &) = delete;
  PhMediaTextureResource &operator=(const PhMediaTextureResource &) = delete;
  PhMediaTextureResource(PhMediaTextureResource &&) = delete;
  PhMediaTextureResource &operator=(PhMediaTextureResource &&) = delete;

  // The input to show, a media asset or a device (PhMediaPlayback::setSource):
  // serialized by id, edited as an object ref.
  void setSource(PhRef<PhResource> source);
  PhRef<PhResource> source() const;
  // Which of the device's sensors, when the source is a device.
  void setSensor(const std::string &name);
  const std::string &sensor() const;
  std::string sourceOptions() const;
  std::string sensorOptions() const;
  bool hasDeviceSource() const;

  // Authoring transport. Applied to the source when one opens and kept here
  // afterwards, so a live input accepts them and simply has nowhere to use
  // them.
  void setLoop(bool loop);
  bool loop() const;
  void setAutoPlay(bool autoPlay);
  bool autoPlay() const;
  void setVolume(float volume);
  float volume() const;
  // Which mix the movie's sound is heard on (PhAudioMixSettings). Empty =
  // master.
  void setAudioBus(const std::string &bus);
  const std::string &audioBus() const;
  void setMute(bool mute);
  bool mute() const;
  void setPlaying(bool playing);
  bool isPlaying() const;
  double duration() const;

  void play();
  void pause();
  void stop();
  void seek(double seconds);

  // The movie's playhead, so a timeline or a Transport node can start it with
  // others. Null for a live input, and until the texture is in use.
  PhTransport *transport() override;

  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override { return true; }
  std::shared_ptr<const PhImage> acquireImage() const override;

protected:
  void onEnable() override;
  void onDisable() override;
};
