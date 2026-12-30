#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhKeyEdits.hpp"
#include "timeline/PhMotionSteps.hpp"
#include "timeline/PhOwnParts.hpp"
#include "timeline/PhShapeMotions.hpp"
#include <animation/PhTimeline.hpp>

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
};

// The motion the keys are, which are of one object and of what is on it:
// `componentOf` answers the component a target is, or null for the object.
// Those of a motion that was put there are that; others are one of its own, in
// which the thing is as it is by itself with its last keys, when it `comesTo`
// that, or else with its first ones. Nothing where nothing changes.
using PhShapeMotions::ComponentOf;
PH_EDITOR_API std::optional<Motion> made(const PhTimeline &timeline,
                                         const PhKeyEdits::Keys &keys,
                                         bool comesTo,
                                         const ComponentOf &componentOf = {});
// Whether it makes a difference for these, all of the object itself, which of
// the two it is; and which it is most likely, for a thing that is like that.
PH_EDITOR_API bool hasSides(const PhTimeline &timeline,
                            const PhKeyEdits::Keys &keys);
PH_EDITOR_API bool comesTo(const PhTimeline &timeline,
                           const PhKeyEdits::Keys &keys,
                           const PhMotionPresets::Subject &subject);

// Whether there is anything of it for that.
PH_EDITOR_API bool takes(const Motion &motion, PhObject &object);
// The motion for each of the objects that takes it, keyed at `time` of what
// `owner` plays; what is of the thing itself on `track` when that is given.
PH_EDITOR_API PhMotionSteps::Placed
placed(PhScene &scene, PhObject *owner,
       const std::vector<std::string> &objectIds, const Motion &motion,
       int track, double time, const std::string &name);

struct Saved {
  std::string id; // its file
  std::string name;
};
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
