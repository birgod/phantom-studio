#pragma once

#include "common/PhEditorApi.hpp"
#include <animation/PhTimeline.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace PhMotionPresets {
struct Subject;
}

// Edits of several keys of a timeline at once, whatever properties, tracks and
// clips they are of: what PhTimelineEdits does with one. A value and nothing
// else, as there.
namespace PhKeyEdits {

// A key of each channel of a property, by its clip's own time.
struct Key {
  int track = -1;
  int clip = -1;
  std::string path;
  double time = 0.0;
  bool operator==(const Key &) const = default;
};
using Keys = std::vector<Key>;
// When the first of them is, on the timeline; 0 without any.
PH_EDITOR_API double beginOf(const PhTimeline &timeline, const Keys &keys);

// Moves them all by as many seconds of the timeline, no farther back than the
// first of them can go, which is where its clip begins; a key where one of them
// comes to is replaced. A clip of a set length is made longer for one that
// would leave it past its end. `keys` are then where they are.
//
// Where they are all the keys of a motion that can be taken off, here as in
// stretch and stagger, that goes by itself: what it is upon stays, and it may
// have others where it comes to (PhMotionPresets::moveAlong).
PH_EDITOR_API bool move(PhTimeline &timeline, Keys &keys, double by);
// Adds `by` to the values one channel of a property has at those of them that
// are its, on that track: the others are of something else. A path has no
// value.
PH_EDITOR_API bool raise(PhTimeline &timeline, const Keys &keys, int track,
                         const std::string &path, size_t channel, double by);
// Moves each to `by` times as far from `about`, a time of the timeline, as it
// is: closer together below 1, farther apart above, and no farther than the
// first of them can go. Not for 0 or less.
PH_EDITOR_API bool stretch(PhTimeline &timeline, Keys &keys, double about,
                           double by);
// Has the keys of one track after another begin `step` seconds later, the first
// of them where the first key of all is: from the top, or `upwards` from the
// bottom. Those of one track go as they are, by as much, and no farther back
// than their clips begin. Of a single track it is one property after another.
PH_EDITOR_API bool stagger(PhTimeline &timeline, Keys &keys, double step,
                           bool upwards = false);
// Where they are all the keys of a motion that can be taken off, what that is
// upon stays (PhMotionPresets::takeOffAll).
PH_EDITOR_API bool remove(PhTimeline &timeline, const Keys &keys);
// How each leads into the next one (PhTimelineEdits::setKeyInterp).
PH_EDITOR_API bool setInterp(PhTimeline &timeline, const Keys &keys,
                             PhKeyInterp interp,
                             const std::optional<PhKeyEase> &ease = {});

// The keys by themselves: an Animation track for each that has some, named and
// pointed as that is, with one clip, in which the first key of all is at 0.
PH_EDITOR_API PhTimeline copy(const PhTimeline &timeline, const Keys &keys);
// Puts copied ones in, the first at `time`. `trackFor` answers which track one
// of the copied goes on, -1 for none, and may add that to the timeline and
// change what is to go there. A property that is keyed as another type there is
// left out. Answers what was put in.
//
// All the keys of a motion that was put there are copied without what that is
// upon, and are put on what there is where they go, as that is: `subjectOf`
// answers what the object is like that a track animates. Without it they are
// from how it was where they came from.
using TrackFor = std::function<int(PhTimeline &, PhTimelineTrack &copied)>;
using SubjectOf =
    std::function<PhMotionPresets::Subject(const std::string &target)>;
PH_EDITOR_API Keys paste(PhTimeline &timeline, const PhTimeline &copied,
                         double time, const TrackFor &trackFor,
                         const SubjectOf &subjectOf = {});

// Copied keys as text, for the clipboard; nothing of a text about something
// else.
PH_EDITOR_API std::string toText(const PhTimeline &copied);
PH_EDITOR_API std::optional<PhTimeline> fromText(std::string_view text);

} // namespace PhKeyEdits
