#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhKeyEdits.hpp"
#include <math/PhTween.hpp>
#include <reflection/PhVariant.hpp>

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhAnimationTrack;
class PhObject;
class PhTimeline;

// Motions ready to be put on something: coming in, going out, and ones that
// have it noticed where it is. What they put there is ordinary keys, made from
// what the thing looks like now, which are moved, eased and staggered as any.
namespace PhMotionPresets {

enum class Kind {
  In,       // from not being there to how it looks now
  Out,      // and from that to not being there
  Emphasis, // from how it looks now back to it
};

// What of a thing changes. Of the first two a step has a part, 1 being how it
// is; of the turns the degrees beside how it is; of the ways how far it is
// along them, as many times as it is wide or high, or else as it is far to go
// until it is out of the picture.
enum class Of {
  Opacity,
  Scale,
  Spin,
  Sway,
  Left,
  Right,
  Top,
  Bottom,
  OutsideLeft,
  OutsideRight,
  OutsideTop,
  OutsideBottom,
  Progress, // the number itself
};

struct Step {
  double at; // of the length of the motion, 0..1
  double amount;
  // The way to the next one.
  PhTweenEasing easing = PhTweenEasing::Linear;
};

struct Part {
  Of of;
  std::vector<Step> steps;
};

struct Preset {
  const char *id;
  const char *name;
  Kind kind;
  double seconds; // from its first key to its last
  std::vector<Part> parts;
};

PH_EDITOR_API std::span<const Preset> all();
PH_EDITOR_API const Preset *find(std::string_view id);

// What a motion is put on, as it is now. What it does not have, or what is not
// its own to change, is left out.
struct Subject {
  struct Value {
    std::string path;
    std::string typeName;
    std::vector<double> numbers;
    // Its own, where these are only shown in their place. Keys do not have it
    // when something went out before it had come in.
    std::vector<double> own = {};
  };
  std::optional<Value> opacity, position, scale, rotation;
  std::optional<Value> progress; // of what moves by itself, from a number on
  // The number of its rotation it spins round by, and the one it sways by.
  size_t spin = 0;
  size_t sway = 0;

  // One unit of the picture to the right, and one up, in the numbers of its
  // position; and how many of them it is wide and high.
  std::array<double, 3> right{1.0, 0.0, 0.0};
  std::array<double, 3> up{0.0, 1.0, 0.0};
  double width = 1.0;
  double height = 1.0;
  // How many it is from being out of the picture, by the left, the right, the
  // top and the bottom. Not of something in no canvas.
  std::optional<std::array<double, 4>> outside;
};
PH_EDITOR_API Subject subjectOf(PhObject &object);
// Whether there is all of it that the motion changes.
PH_EDITOR_API bool takes(const Subject &subject, const Preset &preset);
// The first property the motion changes.
PH_EDITOR_API std::string pathOf(const Subject &subject, const Preset &preset);

// Keys the motion on an Animation track, its first key at `time`. Where one
// begins there already, or one of its kind that comes in or goes out is under
// way, this one takes its place, and what it comes to or starts from is what
// that did: at its beginning a thing that fades in is not to be seen, and that
// is not how it looks. Where another is under way that goes as it did until
// then, and this one on from there; but one that has a thing noticed is upon
// what moves it, which goes on, unless it goes out. Such a one can be taken off
// again, and is when another motion is put where it begins, whatever it was
// upon. Answers what was keyed.
PH_EDITOR_API PhKeyEdits::Keys put(PhTimeline &timeline, int track, double time,
                                   const Preset &preset,
                                   const Subject &subject);

// Those on a track at `time` that have a thing noticed and can be taken off,
// the last one first: no key of theirs was changed, and none is upon them.
PH_EDITOR_API std::vector<const Preset *> putAt(const PhTimeline &timeline,
                                                int track, double time);
// Takes one off, and has the keys as they were without it. Answers what has no
// key any more, with how that is by itself; nothing where there is no such one.
struct Left {
  std::string path;
  PhVariant value;
};
PH_EDITOR_API std::optional<std::vector<Left>>
takeOff(PhTimeline &timeline, int track, double time, const Preset &preset);

// Takes those off a property whose keys are at `times`, all of them and no
// others. False, and nothing is changed, where they are not, or where one was
// put instead of other keys: those are not to come back.
PH_EDITOR_API bool takeOffAll(PhAnimationTrack &property,
                              std::span<const double> times);

// Where the key of a channel at a time is after an edit; nothing where it is
// gone.
using KeyTime = std::function<std::optional<double>(size_t, double)>;
// After an edit of the keys of a property that was `was`: those that come in or
// go out are known still, with what was changed of them, for as long as both
// their ends are there.
PH_EDITOR_API void follow(PhAnimationTrack &property,
                          const PhAnimationTrack &was, const KeyTime &where);

// Has those of a property that can be taken off go where `where` says, whose
// keys are at `times`, all of them and no others: what they are upon stays as
// it is, and they are then upon what is there. `scale` is that of the clip's
// time. Answers where their keys are; nothing, and nothing is changed, where
// they do not go by themselves.
PH_EDITOR_API std::optional<std::vector<double>>
moveAlong(PhAnimationTrack &property, std::span<const double> times,
          double scale, const std::function<double(double)> &where);

// Those of a property whose keys are at `times`, without what they are upon:
// from where that is as they begin, and back to it. Nothing where they are not
// all of the keys of motions as they were put, whichever, and no others.
PH_EDITOR_API std::optional<PhAnimationTrack>
alone(const PhAnimationTrack &property, std::span<const double> times,
      double scale);
// Puts what that gave on another property of the sort, where `where` says, as
// `put` does: upon what moves it, from how it is there or to it. That is of
// `onto`, the thing it goes to, as is how far it is to the outside of the
// picture; all else is as large as it was, and all is where that is not known.
// What somebody changed of one that comes in or goes out is as they have it.
// Answers where their keys are; nothing, and nothing is changed, where they are
// nothing of the kind.
PH_EDITOR_API std::optional<std::vector<double>>
putAlone(PhAnimationTrack &property, const PhAnimationTrack &copied,
         const Subject &onto, double scale, double near,
         const std::function<double(double)> &where);

// Whether a property is one that a motion has by how it is of the thing itself:
// where that is, and how large, turned and to be seen.
PH_EDITOR_API bool isByRest(const PhAnimationTrack &property);
// Has all the keys of such a one be a motion of its own, which goes on another
// thing as one of these does: with its last keys that is as it is by itself, or
// with its first. False for any other property, and with less than two keys.
PH_EDITOR_API bool makeOwn(PhAnimationTrack &property, bool comesTo);

// How the number that `path` of a track is keyed with is when no motion of
// these has it, seen from `time`, where it is `now`.
PH_EDITOR_API double restOf(const PhTimeline &timeline, int track,
                            const std::string &path, double time, double now);

} // namespace PhMotionPresets
