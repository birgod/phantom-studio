#pragma once

#include "animation/PhAnimationTrack.hpp"
#include "core/PhFrameRate.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <optional>
#include <string>
#include <vector>

// A reusable, self-contained animation: a set of property tracks plus timing
// metadata. Pure data with no residency, no scene knowledge and a deterministic
// sampleAll(t). What an asset holds (PhAnimationClipResource), and what a
// timeline has on its Animation tracks.
class PH_API PhAnimationClip {
public:
  struct Sample {
    std::string path;
    PhVariant value;
  };

  PhAnimationClip() = default;

  const std::vector<PhAnimationTrack> &tracks() const { return _tracks; }
  void setTracks(std::vector<PhAnimationTrack> tracks) {
    _tracks = std::move(tracks);
  }
  // Track for a property path, creating one bound to typeName if absent.
  PhAnimationTrack &track(const std::string &path, const std::string &typeName);
  PhAnimationTrack *findTrack(const std::string &path);
  const PhAnimationTrack *findTrack(const std::string &path) const;
  bool removeTrack(const std::string &path);

  // --- Authoring ---
  // Insert/replace one channel key, creating the track and channels as needed.
  void setKeyframe(const std::string &path, const std::string &typeName,
                   size_t channel, const PhKeyframe &key);
  bool removeKeyframe(const std::string &path, size_t channel, double time);
  // Auto-key: decompose a property's current value through its adapter and set
  // a key on every channel at `time`. This is the primitive the editor records
  // on a property edit. Without `interp`, the adapter's (recordedInterp).
  void recordValue(const std::string &path, const std::string &typeName,
                   double time, const PhVariant &currentValue,
                   std::optional<PhKeyInterp> interp = {});

  bool loop() const { return _loop; }
  void setLoop(bool loop) { _loop = loop; }

  PhFrameRate frameRate() const { return _frameRate; }
  void setFrameRate(PhFrameRate rate) { _frameRate = rate; }

  // Explicit duration; when <= 0 the effective duration is the last keyframe
  // across all tracks (see effectiveDuration()).
  double duration() const { return _duration; }
  void setDuration(double duration) { _duration = duration; }
  double effectiveDuration() const;

  // Map a raw playhead time to clip-local time, honoring loop and duration.
  double mapTime(double time) const;

  // Sample every non-empty track at time t (looped/clamped via mapTime).
  std::vector<Sample> sampleAll(double time) const;

private:
  std::vector<PhAnimationTrack> _tracks;
  double _duration = 0.0;
  PhFrameRate _frameRate = PhFrameRate::Fps_60;
  bool _loop = false;
};
