#pragma once

#include "reflection/PhApi.hpp"

// Playback lifecycle of any player (media / audio clip / animation / timeline).
enum class PhPlaybackState {
  Stopped, // at start, not advancing
  Playing, // advancing under its clock
  Paused,  // held at the current time
  Ended,   // reached the end (non-looping)
};

// What a player plays of its material, in seconds.
struct PhPlayRange {
  double start = 0.0; // where it goes back to when it loops
  double end = 0.0;   // where it ends, looping or not
};

/**
 * @brief Common transport contract implemented by every player
 *
 * A pure interface (no stored state, no scene dependency) so a timeline, a
 * graph control node or the property panel can drive any player uniformly.
 * Concrete players own their own (thread-appropriate) state — the media player,
 * for one, reads rate/loop on its decode thread — so this carries the surface,
 * not the storage. Authoring knobs (loop / rate / mute / volume) live here
 * because every player exposes them.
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
  // Where it is as the mix clock (PhAudioServer::mixTime) reads `mixTime`, a
  // moment close to now, going on as it does: to the sample, where position()
  // may be as much as an audio block off. A player that goes by no such clock
  // says where it is.
  virtual double positionAt(double mixTime) const {
    (void)mixTime;
    return position();
  }
  virtual double duration() const = 0; // seconds, 0 when unknown

  // ── Authoring transport ───────────────────────────────────────────────────
  virtual void setLoop(bool loop) = 0;
  virtual bool loop() const = 0;
  virtual void setRate(double rate) = 0;
  virtual double rate() const = 0;
  // How many beats a minute the material was recorded at: it then goes as fast
  // as the music (PhMusicalClock), times the rate. 0 has nothing to do with it,
  // as a player that cannot always does.
  virtual void setTempo(double tempo) { (void)tempo; }
  virtual double tempo() const { return 0.0; }
  // How much of the material goes by in a second now, by both.
  virtual double speed() const { return rate(); }
  // Whether its sound has the pitch it was recorded at whatever the speed,
  // rather than a higher one the faster it goes.
  virtual void setKeepPitch(bool keepPitch) { (void)keepPitch; }
  virtual bool keepPitch() const { return false; }
  // Goes back to `start` when it loops, having played what is before it once,
  // and ends at `end`, looping or not; 0 is the end of the material.
  virtual void setLoopRange(double start, double end) {
    (void)start;
    (void)end;
  }
  virtual PhPlayRange range() const { return {0.0, duration()}; }
  // Silence output without stopping the clock (video keeps playing muted).
  virtual void setMute(bool mute) = 0;
  virtual bool mute() const = 0;
  virtual void setVolume(float volume) = 0;
  virtual float volume() const = 0;

  // ── Starting together ─────────────────────────────────────────────────────
  // Two players told play() in the same frame do not start together: each
  // command lands somewhere in an audio block, and a decoder takes its own
  // time to put out a first frame. So starting together is two steps.
  //
  // cue(): get ready to play from `position` without starting -- whatever
  // cannot happen in an instant (a seek, a decoder filling up) happens now.
  virtual void cue(double position) {
    pause();
    seek(position);
  }
  // Whether the last cue() has finished: the player could start this instant.
  virtual bool isCued() const { return true; }
  // Play from `position` when the mix clock (PhAudioServer::mixTime) reaches
  // `mixTime`. Players given the same moment start on the same sample, and one
  // told too late starts where it would have been by now, so it is still with
  // the others. A sound that plays goes on until then. A player that cannot
  // keep a schedule starts at once.
  virtual void playAt(double mixTime, double position) {
    (void)mixTime;
    seek(position);
    play();
  }
  // Goes on until the mix clock reaches `mixTime` and is paused there: what
  // begins at that moment takes over from it on one sample. Whatever else it is
  // told meanwhile counts instead. False from a player that cannot do it, which
  // is then to be paused as the moment comes.
  virtual bool pauseAt(double mixTime) {
    (void)mixTime;
    return false;
  }
  // Goes on `seconds` further along than it was, at once and without a break:
  // the few microseconds a frame that keep it with a clock elsewhere. Nothing
  // for a player that cannot.
  virtual void nudge(double seconds) { (void)seconds; }
};
