#pragma once

#include "PhAnimationClip.hpp"
#include "PhApi.hpp"
#include "PhFrameRate.hpp"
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
};

// One clip placed on a track: a time placement plus kind-specific payload.
struct PH_API PhTimelineClip {
  double start = 0.0;        // seconds on the timeline
  double timeScale = 1.0;    // >1 plays faster (shorter footprint); animation
  double duration = 0.0;     // explicit footprint (0 = derive from payload)
  PhAnimationClip animation; // Animation kind: the embedded clip
  // Per-kind string reference: Audio/Media = resource id, Activation = target
  // object id, Marker = marker name. Empty for pure Animation clips.
  std::string reference;

  // Footprint on the timeline in seconds.
  double footprint() const;
  // Map a timeline time to this clip's local time.
  double localTime(double time) const;
  bool activeAt(double time) const;
};

// One lane of clips of a single kind.
struct PH_API PhTimelineTrack {
  PhTimelineTrackKind kind = PhTimelineTrackKind::Animation;
  std::string name;
  bool muted = false;
  // Animation: the object its clips animate, by id -- a track is one
  // object's animation, as a layer is in a compositor, so two tracks can
  // animate the same property of two objects. Empty, its paths are bound by
  // the player's path bindings instead (and merged with every other such
  // track's, later tracks winning).
  std::string target;
  std::vector<PhTimelineClip> clips;

  // By-value accessors for reflection (collection properties round-trip through
  // getter/setter methods, like PhSequence).
  std::vector<PhTimelineClip> getClips() const { return clips; }
  void setClips(std::vector<PhTimelineClip> c) { clips = std::move(c); }
};

/**
 * @brief A multi-track timeline (Unity Timeline / UE Sequencer style)
 *
 * Reuses the animation primitives: Animation tracks produce {path,value} samples
 * via each clip's sampleAll, merged with later tracks — then later clips —
 * overriding the same path. Non-animation track kinds are dispatched by
 * PhTimelinePlayer. Pure data, deterministic sampleAll(t), unit-testable.
 * Supersedes the single-lane PhSequence.
 */
class PH_API PhTimeline {
public:
  using Sample = PhAnimationClip::Sample;

  const std::vector<PhTimelineTrack> &tracks() const { return _tracks; }
  std::vector<PhTimelineTrack> getTracks() const { return _tracks; }
  void setTracks(std::vector<PhTimelineTrack> tracks) {
    _tracks = std::move(tracks);
  }
  PhTimelineTrack &addTrack(PhTimelineTrackKind kind, std::string name = {});
  void clear() { _tracks.clear(); }

  double duration() const { return _duration; }
  void setDuration(double duration) { _duration = duration; }
  // Explicit duration when > 0, else the end of the last clip across all tracks.
  double effectiveDuration() const;

  PhFrameRate frameRate() const { return _frameRate; }
  void setFrameRate(PhFrameRate rate) { _frameRate = rate; }

  // Combined property samples at time t from every non-muted Animation track
  // without a target; later tracks, then later clips within a track, override
  // the same path.
  std::vector<Sample> sampleAll(double time) const;
  // One track's samples at time t, later clips overriding the same path;
  // empty for a muted track or one that is not Animation.
  std::vector<Sample> sampleTrack(size_t track, double time) const;

private:
  std::vector<PhTimelineTrack> _tracks;
  double _duration = 0.0;
  PhFrameRate _frameRate = PhFrameRate::Fps_60;
};
