#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhKeyEdits.hpp"
#include "timeline/PhMotionPresets.hpp"
#include <animation/PhAnimationTrack.hpp>
#include <command/PhCommand.hpp>
#include <reflection/PhVariant.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

class PhComponent;
class PhObject;
class PhScene;
class PhSceneNode;
class PhTimeline;

// What putting a motion on something comes to that is more than keys: one step
// of what is added to the scene, what is set there, and the timeline.
namespace PhMotionSteps {

// The step is null when there is nothing to do, and Auto Key has nothing to add
// to it.
struct Placed {
  std::unique_ptr<PhCommand> step;
  PhKeyEdits::Keys keys;
};

// A step of what has been `added` already, which this takes back, and of
// `edits` after it, but for those of what is locked. Null without any.
std::unique_ptr<PhCommand> stepOf(const std::string &name,
                                  std::vector<std::unique_ptr<PhCommand>> added,
                                  std::vector<PhScenePropertyEdit> edits);

// What the keys of a track make of `path`, also after the last of them; nothing
// before its first clip.
std::optional<PhVariant> valueAt(const PhTimeline &timeline, int track,
                                 const std::string &path, double time);

// An object has a track for each of its motions, called what that is; one with
// a name somebody gave it, which is none of `names`, keeps that.
void nameTrack(PhTimeline &timeline, int track, PhObject &component,
               const std::string &motion, std::span<const char *const> names);

// ── From one value to another ────────────────────────────────────────────────

// How a property of something that `owner` animates is at a time: by its keys,
// or by itself where it has none.
PhVariant valueOf(const PhTimeline &timeline, PhObject *owner, PhObject &object,
                  const std::string &path, double time);
bool isKeyed(const PhTimeline &timeline, PhObject *owner, PhObject &object,
             const std::string &path);
// As its keys have it, each as the type's adapter has that.
std::vector<std::vector<double>> valuesOf(const PhTimeline &timeline,
                                          PhObject *owner, PhObject &object,
                                          const std::string &path);

struct Change {
  std::string path;
  std::string typeName;
  // As the type's adapter has them.
  std::vector<double> from, to;
  double seconds = 1.0;
  PhTweenEasing easing = PhTweenEasing::EaseInOutCubic;
};
// Two keys, the first at `time`. What is under way goes on until there and no
// further, and what was to be before the second is gone. False where the owner
// cannot reach it, or where it is keyed as something else.
bool put(PhTimeline &timeline, PhObject *owner, PhObject &object,
         const Change &change, double time, PhKeyEdits::Keys &placed);

// ── What moves by one number ─────────────────────────────────────────────────

// The tracks of a timeline with the keys of the components that bring one thing
// in and out, by a "progress" from 0 to 1.
struct Mover {
  int track;
  bool isLeaving;
};
// Has one that comes in not hide the thing before that where another has it to
// be seen, and one that went out not hide it any longer from then on.
PH_EDITOR_API void join(PhTimeline &timeline, std::span<const Mover> movers);

// What of a component is keyed, and what that does.
struct Keyed {
  PhMotionPresets::Kind kind;
  std::string path;
};

// A motion that is a component beside what it moves, and two keys that take it
// from its beginning to its end.
struct Moving {
  // On no layer yet, and as it is before it begins.
  std::shared_ptr<PhComponent> component;
  std::string name;
  PhMotionPresets::Kind kind;
  std::string path;
  double from = 0.0;
  double to = 1.0;
  double seconds = 1.0;
  PhTweenEasing easing = PhTweenEasing::Linear;
  std::vector<const char *> names; // of all motions of the sort
  // Nothing for a component of another sort.
  std::function<std::optional<Keyed>(const PhComponent &)> keyed;
  // What stays as it is of one that is there already.
  std::vector<std::string> kept;
  // Of a motion of several: how much later than that it begins, and those of it
  // that are there already, which this one is beside and not instead of.
  double after = 0.0;
  std::vector<PhComponent *> beside;
  // Its keys, where they are more than those two: each property's, in seconds
  // from the first one of `path`, whose last is at `seconds`.
  std::vector<PhAnimationTrack> keys;
  // A layer has one of these at most, which is set up for this one whenever
  // there is one.
  bool isOnlyOne = false;
};

// Has `keys`, in seconds from the first one of `path`, whose last is at
// `seconds`, be those of a motion of which `ends` are there, the first and the
// last one of that path. Answers where all are, those two first.
PhKeyEdits::Keys fill(PhTimeline &timeline, const PhKeyEdits::Keys &ends,
                      const std::string &path, double seconds,
                      const std::vector<PhAnimationTrack> &keys);

// What a step is made of, while the scene is as it will be.
struct Making {
  // On their layers while the keys are made, as a clip names its targets by
  // where they are.
  std::vector<std::unique_ptr<PhCommand>> added;
  std::vector<PhScenePropertyEdit> settings;

  // The track for its keys; -1 when it cannot be there, and then it is not.
  // `index` is among the components of the node, past the end the last one.
  int add(PhTimeline &timeline, PhObject *owner, PhSceneNode &node,
          const std::shared_ptr<PhComponent> &component,
          const std::string &path, size_t index = SIZE_MAX);
  // One that nothing moves. Whether it is there then.
  bool add(PhSceneNode &node, const std::shared_ptr<PhComponent> &component,
           size_t index = SIZE_MAX);
  // What is to be so already while the keys are made, as they go by it.
  void set(PhObject &object, const std::string &path, PhVariant value);
  // Keys the motion at `time`, which goes to `placed`. Where one of its kind
  // begins there or is under way, that is set up for this one. Answers the
  // component that has it; null when it cannot be there.
  PhComponent *put(PhScene &scene, PhObject *owner, PhTimeline &timeline,
                   PhSceneNode &node, const Moving &moving, double time,
                   PhKeyEdits::Keys &placed);
  // Has the scene as it was. None where `edits`, of the timeline, are none.
  std::unique_ptr<PhCommand> step(const std::string &name,
                                  std::vector<PhScenePropertyEdit> edits);
};

} // namespace PhMotionSteps
