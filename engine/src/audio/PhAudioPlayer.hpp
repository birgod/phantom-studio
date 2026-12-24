#pragma once

#include "core/PhRef.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhAudioClipResource;
class PhAudioSource;

/**
 * @brief Audio clip playback core
 *
 * The runtime playhead of an audio clip: references a PhAudioClipResource (the
 * shared PCM data asset) and keeps a persistent voice registered with
 * PhAudioServer so it can be played, paused, sought, looped and muted. The
 * device thread reads the voice under atomics; transport calls come from the
 * owning thread. Not a resource — owned by whatever plays it (an audio player
 * component, an editor preview) so each owner plays the clip independently.
 *
 * Device-independent for transport: position / seek / duration work even with
 * no audio device (the voice simply isn't pulled).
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
  void setClip(PhRef<PhAudioClipResource> clip);
  PhRef<PhAudioClipResource> clip() const;

  // Lifecycle: build + register the voice; close reverses. Idempotent. The
  // owner calls these from its own enable / disable.
  void open();
  void close();
  bool isOpen() const;

  // Whether open() also hands the voice to the mixer. A 3D source turns this
  // off and registers something that places the sound first -- the transport
  // is the same either way, so the two share this player rather than each
  // growing their own.
  void setAutoRegister(bool autoRegister);
  bool autoRegister() const;
  PhAudioSource *voice() const;

  // Which mix the voice goes to, by name. Empty is the master mix. Takes
  // effect at once on an open player.
  void setBus(const std::string &bus);
  const std::string &bus() const;

  // ── PhTransport ───────────────────────────────────────────────────────────
  void play() override;
  void pause() override;
  void stop() override;
  void seek(double seconds) override;
  // Starts on the frame of the mix clock that `mixTime` falls on. A clip is
  // already in memory, so it is always cued.
  void playAt(double mixTime, double position) override;
  bool pauseAt(double mixTime) override;
  void nudge(double seconds) override;
  PhPlaybackState playbackState() const override;
  double position() const override;
  double positionAt(double mixTime) const override;
  double duration() const override;
  void setLoop(bool loop) override;
  bool loop() const override;
  void setRate(double rate) override;
  double rate() const override;
  void setTempo(double tempo) override;
  double tempo() const override;
  double speed() const override;
  void setKeepPitch(bool keepPitch) override;
  bool keepPitch() const override;
  void setLoopRange(double start, double end) override;
  PhPlayRange range() const override;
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
