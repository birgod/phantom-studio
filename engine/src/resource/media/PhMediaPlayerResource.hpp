#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhResource.hpp"
#include <memory>
#include <string>

class PhImage;
class PhAudioBuffer;
class PhMediaSourceResource;

/**
 * @brief Media playback engine (decode + clock + A/V sync + transport)
 *
 * The single orchestrator of a media file. Owns a PhMediaDecoder, a decode
 * thread, a bounded video frame queue, and an audio source registered with
 * PhAudioServer. The master clock is the audio clock when audio is playing,
 * otherwise wall time — so playback works both in the editor and headless.
 *
 * Display is decoupled: consumers pull the current frame via acquireFrame()
 * (a thin texture adapter is all that is needed to show it). Audio output is
 * decoupled too: the player feeds PhAudioServer, independent of any display.
 */
class PH_API PhMediaPlayerResource : public PhResource {
public:
  enum class State { Stopped, Playing, Paused, Ended };

  // Internal: free-running clock (audio or wall time). External: the master
  // clock is pushed by a driver (e.g. a timeline) via setExternalTime().
  enum class ClockMode { Internal, External };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMediaPlayerResource();
  ~PhMediaPlayerResource() override;

  PhMediaPlayerResource(const PhMediaPlayerResource &) = delete;
  PhMediaPlayerResource &operator=(const PhMediaPlayerResource &) = delete;
  PhMediaPlayerResource(PhMediaPlayerResource &&) = delete;
  PhMediaPlayerResource &operator=(PhMediaPlayerResource &&) = delete;

  // Source: the shared asset this playhead decodes. Multiple players may
  // reference one source to play it independently.
  void setSource(PhSharedRef<PhMediaSourceResource> source);
  PhSharedRef<PhMediaSourceResource> getSource() const;

  // Convenience path fallback used when no source ref is set (programmatic /
  // headless). The source ref takes precedence when present.
  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;
  bool loadSource(const std::string &path) override;

  // Stream info (valid after load)
  bool hasVideo() const;
  bool hasAudio() const;
  int videoWidth() const;
  int videoHeight() const;
  double duration() const;

  // Transport
  void play();
  void pause();
  void stop();
  void seek(double seconds);
  State getState() const;
  bool isPlaying() const;
  // Writable transport toggle (play/pause) so the inspector can drive playback.
  void setPlaying(bool playing);
  double position() const; // master clock, seconds

  // Clock source. In External mode the master clock follows setExternalTime()
  // (used by a timeline driver); play/pause/wall time are ignored.
  void setClockMode(ClockMode mode);
  ClockMode getClockMode() const;
  void setExternalTime(double seconds);

  // Authoring properties (serialized)
  void setLoop(bool loop);
  bool getLoop() const;
  void setAutoPlay(bool autoPlay);
  bool getAutoPlay() const;
  void setVolume(float volume);
  float getVolume() const;
  void setRate(float rate);
  float getRate() const;

  // Display seam: the decoded frame matching the master clock (drops stale
  // frames, holds the current one until the next is due). nullptr until ready.
  std::shared_ptr<PhImage> acquireFrame();

  // Audio-graph seam: drains the samples played out to the device since the
  // last call into one block (the audio analog of acquireFrame). Graph-rate,
  // decoupled from the device by a ring tap; drops oldest on overflow. Only
  // produces while an audio device is open and playing. nullptr when empty.
  std::shared_ptr<PhAudioBuffer> acquireAudioBuffer();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  void openMedia();  // (re)open decoder + audio source + decode thread
  void closeMedia(); // stop decode thread + release decoder/audio
};
