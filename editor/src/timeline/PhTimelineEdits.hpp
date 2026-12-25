#pragma once

#include <animation/PhKeyframe.hpp>

#include <optional>
#include <string>

enum class PhTimelineMarkerAction;
enum class PhTimelineTrackKind;
class PhTimeline;
class PhVariant;

// The Timeline panel's edits, on a timeline value and nothing else, so
// they can be tested without a scene. PhTimelineModel applies them to a copy
// of the owner's "timeline" property and hands the result to the command
// system for undo. Indices are track / clip positions as the timeline stores
// them; every edit answers whether it changed anything.
namespace PhTimelineEdits {

// Where a clip ends on the timeline.
double clipEnd(const PhTimeline &timeline, int track, int clip);
// Where the last clip of any track ends: what "fit" sets the duration to.
double clipsEnd(const PhTimeline &timeline);

// The music it is arranged to (PhTimeline::tempo and what goes with it), each
// held to what a timeline takes.
bool setBeats(PhTimeline &timeline, double tempo, int beatsPerBar, int beatUnit,
              double firstBar);

// A marker that gets another name is still what others jump to.
bool setClip(PhTimeline &timeline, int track, int clip, double start,
             double duration, const std::string &reference);
// Puts the front edge of a clip at `start` and leaves its end and what it plays
// where they are: that begins later in what it plays, of which `perSecond`
// seconds go by in one of the timeline. Not of a clip with keys, nor past where
// what it plays begins.
bool trimClip(PhTimeline &timeline, int track, int clip, double start,
              double perSecond = 1.0);
// Where in what it plays a clip begins.
bool setClipFrom(PhTimeline &timeline, int track, int clip, double from);
// Whether the clips of such a track begin somewhere in what they play.
bool hasFrom(PhTimelineTrackKind kind);
// What the timeline does at a marker, and the one a Jump goes to.
bool setMarkerAction(PhTimeline &timeline, int track, int clip,
                     PhTimelineMarkerAction action, const std::string &jumpTo);
// A copy of the clip right after it on the same track; the copy is appended
// last, so its index is the track's old clip count.
bool duplicateClip(PhTimeline &timeline, int track, int clip);
// Moves the clip to where the clip before it on the same track ends (0 when it
// is the first), closing the gap between them.
bool packClip(PhTimeline &timeline, int track, int clip);

bool renameTrack(PhTimeline &timeline, int track, const std::string &name);
bool deleteTrack(PhTimeline &timeline, int track);
// Takes the track out and puts it back at `to`, so the tracks after it shift.
bool moveTrack(PhTimeline &timeline, int track, int to);
// How fast a clip plays what it names; what it takes up stays as it is.
bool setClipSpeed(PhTimeline &timeline, int track, int clip, double speed);
// Of a scene, in seconds: neither is longer than the clip has room for.
bool setClipFades(PhTimeline &timeline, int track, int clip, double fadeIn,
                  double fadeOut);
// Whether an Animation track is recorded on.
bool setTrackRecord(PhTimeline &timeline, int track, bool record);
// The object an Animation track animates.
bool setTrackTarget(PhTimeline &timeline, int track, const std::string &target);

// ── Keys ────────────────────────────────────────────────────────────────────
// A key's time is the clip's own (local) time, as the clip stores it; a
// timeline time maps in by the clip's start and time scale.

// The clip of an Animation track a key at timeline `time` belongs in: the one
// over it, else the last one starting before it; -1 when it comes before
// every clip (or there are none).
int clipForKey(const PhTimeline &timeline, int track, double time);
// Keys `value` (the property's current value) on every channel of `path` at
// timeline `time`, in the clip clipForKey picks -- stretching that clip when
// its length is set and the key falls past it. A track's keys stay in one
// clip, as a layer's do: an empty track gets a clip from 0 as long as its
// keys, and a key before every clip draws the first one back to it (its keys
// staying where they are on the timeline).
bool addKey(PhTimeline &timeline, int track, double time,
            const std::string &path, const std::string &typeName,
            const PhVariant &value);
// Every channel's key of `path` at local time `from` moves to `to` (clamped
// at 0); an empty path moves them on every path of the clip, as a summary row
// of a property group does.
bool moveKeys(PhTimeline &timeline, int track, int clip,
              const std::string &path, double from, double to);
bool deleteKeys(PhTimeline &timeline, int track, int clip,
                const std::string &path, double time);
// How the key leads into the next one: with `ease` where that has a part in
// it, else with the one it has.
bool setKeyInterp(PhTimeline &timeline, int track, int clip,
                  const std::string &path, double time, PhKeyInterp interp,
                  const std::optional<PhKeyEase> &ease = {});
// One channel's key, led on along a curve with these handles (PhKeyEase).
bool setKeyHandles(PhTimeline &timeline, int track, int clip,
                   const std::string &path, int channel, double time,
                   const PhVector2f &leave, const PhVector2f &arrive);
// One channel's key, moved in time and value (a curve-editor drag).
bool moveChannelKey(PhTimeline &timeline, int track, int clip,
                    const std::string &path, int channel, double from,
                    double to, double value);
// `path` taken out of every clip of the track.
bool removeProperty(PhTimeline &timeline, int track, const std::string &path);

} // namespace PhTimelineEdits
