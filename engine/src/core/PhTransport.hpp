#pragma once

#include "PhApi.hpp"

// Playback lifecycle of any player (media / audio clip / animation / timeline).
enum class PhPlaybackState {
  Stopped, // at start, not advancing
  Playing, // advancing under its clock
  Paused,  // held at the current time
  Ended,   // reached the end (non-looping)
};

// Clock source of a player. External lets a driver (a timeline / graph) push the
// master time via setExternalTime(); the player's own play/pause/wall clock is
// then ignored so several players can be scrubbed in lockstep.
enum class PhClockMode { Internal, External };

/**
 * @brief Common transport contract implemented by every player
 *
 * A pure interface (no stored state, no scene dependency) so a timeline, a graph
 * control node or the
 * property panel can drive any player uniformly. Concrete players own their own
 * (thread-appropriate) state — the media player, for one, reads rate/loop on its
 * decode thread — so this carries the surface, not the storage. Authoring knobs
 * (loop / rate / mute / volume) live here because every player exposes them.
 */
class PH_API PhTransport {
public:
  virtual ~PhTransport() = default;

  // ── Commands ──────────────────────────────────────────────────────────────
  virtual void play() = 0;
  virtual void pause() = 0;
  virtual void stop() = 0;
  virtual void seek(double seconds) = 0;

  // ── State / query ─────────────────────────────────────────────────────────
  virtual PhPlaybackState playbackState() const = 0;
  virtual bool isPlaying() const {
    return playbackState() == PhPlaybackState::Playing;
  }
  virtual double position() const = 0; // master clock, seconds
  virtual double duration() const = 0; // seconds, 0 when unknown

  // ── Authoring transport ───────────────────────────────────────────────────
  virtual void setLoop(bool loop) = 0;
  virtual bool loop() const = 0;
  virtual void setRate(double rate) = 0;
  virtual double rate() const = 0;
  // Silence output without stopping the clock (video keeps playing muted).
  virtual void setMute(bool mute) = 0;
  virtual bool mute() const = 0;
  virtual void setVolume(float volume) = 0;
  virtual float volume() const = 0;

  // ── Clock source ──────────────────────────────────────────────────────────
  // Default: Internal-only. External-capable players override these.
  virtual void setClockMode(PhClockMode) {}
  virtual PhClockMode clockMode() const { return PhClockMode::Internal; }
  virtual void setExternalTime(double /*seconds*/) {}
};
