#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhTransport.hpp"
#include <memory>
#include <string>

class PhImage;
class PhAudioBuffer;
class PhMediaSourceResource;

/**
 * @brief Media playback core (decode + clock + A/V sync + transport)
 *
 * The runtime playhead of a media file: owns a PhMediaDecoder, a decode thread,
 * a bounded video frame queue, and a sound source registered with
 * PhSoundServer. The master clock is the audio clock when audio is playing,
 * otherwise wall time — so playback works both in the editor and headless.
 *
 * Not a resource: it references a PhMediaSourceResource (the shared data asset)
 * and is owned by whatever needs its output — a PhVideoTextureResource for
 * video, a graph source node for CPU frames/audio. One source can back many
 * players, so each owner plays it independently. Display is decoupled
 * (acquireFrame); audio output feeds the device directly, independent of any
 * display.
 */
class PH_API PhMediaPlayer : public PhTransport {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMediaPlayer();
  ~PhMediaPlayer() override;

  PhMediaPlayer(const PhMediaPlayer &) = delete;
  PhMediaPlayer &operator=(const PhMediaPlayer &) = delete;
  PhMediaPlayer(PhMediaPlayer &&) = delete;
  PhMediaPlayer &operator=(PhMediaPlayer &&) = delete;

  // Source: the shared data asset this playhead decodes. Reopens when open.
  void setSource(PhSharedRef<PhMediaSourceResource> source);
  PhSharedRef<PhMediaSourceResource> getSource() const;

  // Convenience path fallback used when no source ref is set (programmatic /
  // headless). The source ref takes precedence when present.
  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;

  // Take frames in their compressed form when the codec stores GPU-ready blocks
  // (HAP). Set by owners that hand frames to a texture; a CPU consumer leaves
  // it off and keeps the RGBA8 guarantee. Applied at the next open().
  void setAcceptCompressedVideo(bool accept);
  bool acceptCompressedVideo() const;

  // Lifecycle: open the decoder + device source + decode thread; close
  // reverses. Idempotent. The owner calls these from its own enable / disable
  // so the referenced source is reference-counted like any other resource use.
  void open();
  void close();
  bool isOpen() const;

  // Stream info (valid after open)
  bool hasVideo() const;
  bool hasAudio() const;
  int videoWidth() const;
  int videoHeight() const;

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
  void setClockMode(PhClockMode mode) override;
  PhClockMode clockMode() const override;
  void setExternalTime(double seconds) override;

  // Authoring: start playing as soon as the player opens.
  void setAutoPlay(bool autoPlay);
  bool autoPlay() const;
  // Writable transport toggle (play/pause) for inspectors.
  void setPlaying(bool playing);

  // Display seam: the decoded frame matching the master clock (drops stale
  // frames, holds the current one until the next is due). nullptr until ready.
  std::shared_ptr<PhImage> acquireFrame();

  // Audio-graph seam: drains the samples played out to the device since the
  // last call into one block. Graph-rate, decoupled from the device by a ring
  // tap; drops oldest on overflow. Produces only while a device is open and
  // playing. nullptr when empty.
  std::shared_ptr<PhAudioBuffer> acquireAudioBuffer();

private:
  void openMedia();
  void closeMedia();
};
