#pragma once

#include "animation/PhAnimationClip.hpp"
#include "core/PhFrameRate.hpp"
#include "reflection/PhApi.hpp"

#include <optional>
#include <string>
#include <vector>

// Kind of a timeline lane. Animation drives reflected properties; the others
// are dispatched by PhTimelinePlayer to sub-players / the scene (added in later
// phases) but the timeline data model carries them all.
enum class PhTimelineTrackKind {
  Animation,  // clips = embedded PhAnimationClip -> {path,value} samples
  Audio,      // clips reference an audio clip resource
  Media,      // clips reference a media source resource
  Activation, // clips toggle an object active over a range
  Marker,     // point signals
  Music,    // clips play the musical clock (PhMusicalClock) from its beginning
  Timeline, // clips play another timeline of the scene, as a part of this one
  Scene,    // clips play another scene, from its beginning (PhScenePlayer)
  // Clips have the target, an Animation, play one of the clips it can: over
  // what it plays itself, and where two overlap going over from one to the
  // other (PhAnimationHost::direct).
  AnimationClips,
};

// What the timeline does as it plays up to a marker, besides saying so.
enum class PhTimelineMarkerAction {
  None,
  Pause, // stops there, until it is told to play on
  Jump,  // goes on from the marker `jumpTo`
};

// One clip placed on a track: a time placement plus kind-specific payload.
struct PH_API PhTimelineClip {
  double start = 0.0;     // seconds on the timeline
  double timeScale = 1.0; // >1 plays faster (shorter footprint); animation
  double duration = 0.0;  // explicit footprint (0 = derive from payload)
  // Where in what it plays it begins, in seconds of that: what was cut off its
  // front. For a clip that has a player.
  double from = 0.0;
  PhAnimationClip animation; // Animation kind: the embedded clip
  // Per-kind string reference: Audio/Media = resource id, Activation = target
  // object id, Marker = marker name, Timeline = the object that plays it, Scene
  // = the scene's id, AnimationClips = that of a clip of the target. Empty for
  // pure Animation clips.
  std::string reference;
  // Marker kind. One with a duration is a range, which the playhead is in or
  // is not; what it does it does where it begins.
  PhTimelineMarkerAction action = PhTimelineMarkerAction::None;
  std::string jumpTo; // the name of another marker
  // Seconds it comes in over, and goes out: a scene's sound, and an animation
  // clip over what is there without it.
  double fadeIn = 0.0;
  double fadeOut = 0.0;

  // Footprint on the timeline in seconds.
  double footprint() const;
  // Map a timeline time to this clip's local time.
  double localTime(double time) const;
  bool activeAt(double time) const;
  // Whether a key at `local`, a time of its own, is before its end, where a
  // length is set: its own, or its animation's, which plays no keys past that.
  bool reaches(double local) const;
  // Makes those longer that end before it.
  void reachTo(double local);
};

// One lane of clips of a single kind.
struct PH_API PhTimelineTrack {
  PhTimelineTrackKind kind = PhTimelineTrackKind::Animation;
  std::string name;
  bool muted = false;
  // Animation: the object its clips animate, by id -- a track is one
  // object's animation, as a layer is in a compositor, so two tracks can
  // animate the same property of two objects. Empty, it animates nothing.
  // AnimationClips: the Animation that plays them.
  std::string target;
  // Animation: what its target does with the properties it keys is taken down
  // while the timeline records (PhTimelinePlayer::setRecording).
  bool record = false;
  std::vector<PhTimelineClip> clips;

  // Its clips that are over `time`, each over the one before, and how much of a
  // say it has over that: less than 1 while it comes in or goes out. One that
  // begins before another ends, and ends after it, comes in for as long as they
  // overlap.
  struct Shown {
    const PhTimelineClip *clip = nullptr;
    double weight = 1.0;
  };
  std::vector<Shown> shownAt(double time) const;

  // Whether it is an Animation track with keys for `path`.
  bool keys(const std::string &path) const;
  // The clip a key at `time` belongs in: the one over it, else the last one
  // starting before it; -1 when it comes before every clip (or there are none).
  int clipForKey(double time) const;
  // That clip, reaching to `time`: stretched when a length is set and ends
  // before (PhTimelineClip::reachTo); made, from the start, when there is none;
  // and the first one drawn back when it begins later, its keys staying where
  // they are.
  PhTimelineClip &clipToKeyAt(double time);
};

/**
 * @brief A multi-track timeline (Unity Timeline / UE Sequencer style)
 *
 * Reuses the animation primitives: each Animation track produces {path,value}
 * samples for its target via its clips' sampleAll, later clips overriding the
 * same path. Non-animation track kinds are dispatched by PhTimelinePlayer.
 * Pure data, deterministic sampleTrack(i, t), unit-testable.
 */
class PH_API PhTimeline {
public:
  using Sample = PhAnimationClip::Sample;

  const std::vector<PhTimelineTrack> &tracks() const { return _tracks; }
  void setTracks(std::vector<PhTimelineTrack> tracks) {
    _tracks = std::move(tracks);
  }
  PhTimelineTrack &addTrack(PhTimelineTrackKind kind, std::string name = {});
  PhTimelineTrack &track(size_t index) { return _tracks[index]; }
  void clear() { _tracks.clear(); }

  double duration() const { return _duration; }
  void setDuration(double duration) { _duration = duration; }
  // Explicit duration when > 0, else the end of the last clip across all
  // tracks.
  double effectiveDuration() const;

  // Where the marker called `name` is, the first of them; nothing when there
  // is none.
  std::optional<double> markerTime(const std::string &name) const;

  PhFrameRate frameRate() const { return _frameRate; }
  void setFrameRate(PhFrameRate rate) { _frameRate = rate; }

  // The music it is arranged to, in the terms of PhMusicalClock: what it is
  // ruled in and its clips and keys are placed on. It plays the same without.
  // Quarter notes a minute; 0 when it is arranged to none.
  double tempo() const { return _tempo; }
  void setTempo(double tempo);
  int beatsPerBar() const { return _beatsPerBar; }
  void setBeatsPerBar(int beats);
  // The note a beat is: 4 a quarter, 8 an eighth.
  int beatUnit() const { return _beatUnit; }
  void setBeatUnit(int unit);
  // Where the first bar begins, in seconds.
  double firstBar() const { return _firstBar; }
  void setFirstBar(double seconds);

  // One track's samples at time t, later clips overriding the same path;
  // empty for a muted track or one that is not Animation.
  std::vector<Sample> sampleTrack(size_t track, double time) const;
  // What its clips that ended after `since` and before `time` came to, of each
  // path the one that ended last. They have no say in it any more, but a look
  // that comes after them has not seen them end.
  struct Ended : Sample {
    double end = 0.0;
  };
  std::vector<Ended> sampleEnded(size_t track, double since, double time) const;

private:
  std::vector<PhTimelineTrack> _tracks;
  double _duration = 0.0;
  PhFrameRate _frameRate = PhFrameRate::Fps_60;
  double _tempo = 0.0;
  int _beatsPerBar = 4;
  int _beatUnit = 4;
  double _firstBar = 0.0;
};
