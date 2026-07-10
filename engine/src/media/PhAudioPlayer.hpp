#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhTransport.hpp"
#include <memory>

class PhAudioClipResource;

/**
 * @brief Audio clip playback core
 *
 * The runtime playhead of an audio clip: references a PhAudioClipResource (the
 * shared PCM data asset) and keeps a persistent voice registered with
 * PhSoundServer so it can be played, paused, sought, looped and muted. The
 * device thread reads the voice under atomics; transport calls come from the
 * owning thread. Not a resource — owned by whatever plays it (an audio player
 * component, an editor preview) so each owner plays the clip independently.
 *
 * Device-independent for transport: position / seek / duration work even with no
 * audio device (the voice simply isn't pulled).
 */
class PH_API PhAudioPlayer : public PhTransport {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioPlayer();
  ~PhAudioPlayer() override;

  PhAudioPlayer(const PhAudioPlayer &) = delete;
  PhAudioPlayer &operator=(const PhAudioPlayer &) = delete;
  PhAudioPlayer(PhAudioPlayer &&) = delete;
  PhAudioPlayer &operator=(PhAudioPlayer &&) = delete;

  // Clip data (refType): the shared asset this player voices.
  void setClip(PhSharedRef<PhAudioClipResource> clip);
  PhSharedRef<PhAudioClipResource> getClip() const;

  // Lifecycle: build + register the voice; close reverses. Idempotent. The
  // owner calls these from its own enable / disable.
  void open();
  void close();
  bool isOpen() const;

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override;
  void pause() override;
  void stop() override;
  void seek(double seconds) override;
  PhPlaybackState playbackState() const override;
  double position() const override;
  double duration() const override;
  void setLoop(bool loop) override;
  bool loop() const override;
  void setRate(double rate) override;
  double rate() const override;
  void setMute(bool mute) override;
  bool mute() const override;
  void setVolume(float volume) override;
  float volume() const override;

  // Authoring: start playing as soon as the player opens.
  void setAutoPlay(bool autoPlay);
  bool autoPlay() const;
  // Writable transport toggle (play/pause) for inspectors.
  void setPlaying(bool playing);
};
