#pragma once

#include "core/PhRef.hpp"
#include "core/PhTransport.hpp"
#include "media/PhMediaSource.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhImage;
class PhAudioBuffer;
class PhVideoReading;
class PhMovieResource;

/**
 * @brief Media playback core (decode + clock + A/V sync + transport)
 *
 * The runtime playhead of a media file: owns a PhMediaDecoder, a decode thread,
 * a bounded video frame queue, and a sound source registered with
 * PhAudioServer. The master clock is the audio clock when audio is playing,
 * otherwise wall time — so playback works both in the editor and headless —
 * and the mix clock once playAt() has anchored it, or when it goes at another
 * speed than it was recorded at.
 *
 * Not a resource: it references a PhMovieResource (the shared data asset)
 * and is owned by whatever needs its output — a PhMediaTextureResource for
 * video, a graph source node for CPU frames/audio. One source can back many
 * players, so each owner plays it independently. Display is decoupled
 * (acquireFrame); audio output feeds the device directly, independent of any
 * display.
 */
class PH_API PhMediaPlayer : public PhTransport, public PhMediaSource {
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
  void setSource(PhRef<PhMovieResource> source);
  PhRef<PhMovieResource> source() const;

  // Convenience path fallback used when no source ref is set (programmatic /
  // headless). The source ref takes precedence when present.
  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const;

  // How to read the pictures where that is not as the file says. A change in it
  // is a new frame (frameCount), so that a paused picture follows too -- for an
  // owner that takes frames as they come (setAcceptCompressedVideo). For one
  // that reads pixels, it is in what is decoded from then on. Set before
  // open().
  void setReading(std::shared_ptr<const PhVideoReading> reading);

  // Take frames in the form the GPU takes them: GPU-ready blocks (HAP) or the
  // decoder's NV12. Set by owners that hand frames to a texture; a CPU
  // consumer leaves it off and keeps the RGBA8 guarantee. Applied at the next
  // open().
  void setAcceptCompressedVideo(bool accept) override;
  void setAudioBus(const std::string &bus) override;
  bool acceptCompressedVideo() const;

  // Lifecycle: open the decoder + device source + decode thread; close
  // reverses. Idempotent. The owner calls these from its own enable / disable
  // so the referenced source is reference-counted like any other resource use.
  bool open() override;
  void close() override;
  bool isOpen() const override;

  // The playhead this source has. A movie is the one media source that can be
  // positioned in time, which is what makes it owned per consumer rather than
  // shared: two textures may legitimately want different moments of one file.
  PhTransport *transport() override { return this; }

  // Rises when the frame matching the clock changes.
  uint64_t frameCount() const override;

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
  double positionAt(double mixTime) const override;
  double duration() const override;
  void setLoop(bool loop) override;
  bool loop() const override;
  // From 0, which stands still, to 8.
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
  // Cued once the seek has landed and both streams have decoded up to it.
  bool isCued() const override;
  // Anchors the picture and the sound to the mix clock: both follow it from
  // then on, rather than the movie's own sound or the wall.
  void playAt(double mixTime, double position) override;
  // The picture stands there as well, on the last one before that moment.
  bool pauseAt(double mixTime) override;
  // Once playAt() has anchored it.
  void nudge(double seconds) override;

  // Authoring: start playing as soon as the player opens.
  void setAutoPlay(bool autoPlay);
  bool autoPlay() const;
  // Writable transport toggle (play/pause) for inspectors.
  void setPlaying(bool playing);

  // Display seam: the decoded frame matching the master clock (drops stale
  // frames, holds the current one until the next is due). Invalid until ready.
  PhVideoFrame acquireFrame() override;

  // Audio-graph seam: drains the samples played out to the device since the
  // last call into one block. Graph-rate, decoupled from the device by a ring
  // tap; drops oldest on overflow. Produces only while a device is open and
  // playing. nullptr when empty.
  std::shared_ptr<PhAudioBuffer> acquireAudioBuffer();

private:
  void openMedia();
  void closeMedia();
};
