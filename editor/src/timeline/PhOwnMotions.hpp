#pragma once

#include "common/PhEditorApi.hpp"
#include "common/PhNamedFiles.hpp"
#include "timeline/PhKeyEdits.hpp"
#include "timeline/PhMotionSteps.hpp"
#include "timeline/PhOwnParts.hpp"
#include "timeline/PhShapeLooks.hpp"
#include "timeline/PhShapeMotions.hpp"
#include <animation/PhTimeline.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace PhMotionPresets {
struct Subject;
}

// The motions somebody made of keys, to be put on anything in any project: a
// file each, under user://motions.
namespace PhOwnMotions {

struct Motion {
  // Copied keys (PhKeyEdits::copy), put there as those are pasted. A track is
  // of the thing itself, with no target, or of a part, whose number that is
  // then, the first being 1.
  PhTimeline keys;
  std::vector<PhOwnParts::Part> parts;
  // How the shapes it is put on are drawn.
  std::optional<PhShapeMotions::Own> drawing;
  // What their colours, their corners and their paths do.
  std::optional<PhShapeLooks::Own> looks;
  // How the texts under the thing look which have no motion of their own, from
  // the top; nothing for one that has no outlines.
  struct Text {
    std::string name;
    std::optional<PhShapeLooks::Own> looks;
  };
  std::vector<Text> texts;

  // One of several layers has all of it in these, and nothing above. They are
  // in the order of the scene.
  std::vector<Motion> layers;
  bool isRooted = false; // the first of them has the others under it
  // Of one of those: what it is called, and how much later than the first of
  // them it begins.
  std::string name;
  double after = 0.0;
};

// The motion the keys are, of nodes and of what is on them: `objectOf` answers
// what a target is; without it all are of one thing. Those of a motion that was
// put there are that; others are one of its own, in which the thing is as it is
// by itself with its last keys, when it `comesTo` that, or else with its first
// ones. Where that is not said it is as is most likely for each. Nothing where
// nothing changes. The shadows and the extrusions of a text that move are given
// to one that has none; `withOutlines` has it give all its outlines so, also
// those that nothing moves, and those of the texts under what moves.
using ObjectOf = std::function<PhObject *(const std::string &target)>;
PH_EDITOR_API std::optional<Motion> made(const PhTimeline &timeline,
                                         const PhKeyEdits::Keys &keys,
                                         std::optional<bool> comesTo,
                                         const ObjectOf &objectOf = {},
                                         bool withOutlines = false);
// Whether there are any of those.
PH_EDITOR_API bool hasOutlines(const PhTimeline &timeline,
                               const PhKeyEdits::Keys &keys,
                               const ObjectOf &objectOf);
// Whether it makes a difference for these, all of the object itself, which of
// the two it is; and which it is most likely, for a thing that is like that.
PH_EDITOR_API bool hasSides(const PhTimeline &timeline,
                            const PhKeyEdits::Keys &keys);
PH_EDITOR_API bool comesTo(const PhTimeline &timeline,
                           const PhKeyEdits::Keys &keys,
                           const PhMotionPresets::Subject &subject);

// What each layer of one of several goes on, null for none. First what is
// called as that is, then what has all it moves, from the top. Where there are
// fewer objects than that what is under them is looked through as well.
PH_EDITOR_API std::vector<PhObject *>
assigned(const Motion &motion, const std::vector<PhObject *> &objects);
// What a layer of one of several could go on, from the top: those of the
// objects, and all under them, that have something it moves.
PH_EDITOR_API std::vector<PhObject *>
choices(const Motion &layer, const std::vector<PhObject *> &objects);
// What a layer moves: the paths of its keys, and what is on it that moves it.
PH_EDITOR_API std::vector<std::string> movedBy(const Motion &layer);
// Whether there is anything of it for these; of one of several for two of them.
PH_EDITOR_API bool takes(const Motion &motion,
                         const std::vector<PhObject *> &objects);
// The motion for each of the objects that takes it, keyed at `time` of what
// `owner` plays; what is of the thing itself on `track` when that is given. One
// of several goes on all of them once.
PH_EDITOR_API PhMotionSteps::Placed
placed(PhScene &scene, PhObject *owner,
       const std::vector<std::string> &objectIds, const Motion &motion,
       int track, double time, const std::string &name);

// One of several with each layer on the object of that place, "" for none.
PH_EDITOR_API PhMotionSteps::Placed
placedOn(PhScene &scene, PhObject *owner,
         const std::vector<std::string> &objectIds, const Motion &motion,
         double time, const std::string &name);

using Saved = PhNamedFiles::File;
// By their names. Read from the folder each time.
PH_EDITOR_API std::vector<Saved> all();
PH_EDITOR_API bool has(const std::string &name);
PH_EDITOR_API std::optional<Motion> read(const std::string &id);
// One of this name goes into the trash. Its file; empty, with `error`, when it
// cannot be.
PH_EDITOR_API std::string save(const Motion &motion, const std::string &name,
                               std::string &error);
// Into the trash.
PH_EDITOR_API bool remove(const std::string &id);

} // namespace PhOwnMotions
