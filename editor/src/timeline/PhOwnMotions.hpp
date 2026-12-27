#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhKeyEdits.hpp"
#include <animation/PhTimeline.hpp>

#include <optional>
#include <string>
#include <vector>

namespace PhMotionPresets {
struct Subject;
}

// The motions somebody made of keys, to be put on anything in any project: a
// file each, under user://motions. What is in one is copied keys
// (PhKeyEdits::copy), of no object, and it is put there as those are pasted.
namespace PhOwnMotions {

// The motion the keys are, which are of one object. Those of a motion that was
// put there are that; others are one of its own, in which the thing is as it is
// by itself with its last keys, when it `comesTo` that, or else with its first
// ones. Nothing where nothing changes.
PH_EDITOR_API std::optional<PhTimeline>
made(const PhTimeline &timeline, const PhKeyEdits::Keys &keys, bool comesTo);
// Whether it makes a difference for these which of the two it is; and which it
// is most likely, for a thing that is like that.
PH_EDITOR_API bool hasSides(const PhTimeline &timeline,
                            const PhKeyEdits::Keys &keys);
PH_EDITOR_API bool comesTo(const PhTimeline &timeline,
                           const PhKeyEdits::Keys &keys,
                           const PhMotionPresets::Subject &subject);

struct Saved {
  std::string id; // its file
  std::string name;
};
// By their names. Read from the folder each time.
PH_EDITOR_API std::vector<Saved> all();
PH_EDITOR_API bool has(const std::string &name);
PH_EDITOR_API std::optional<PhTimeline> read(const std::string &id);
// One of this name goes into the trash. Its file; empty, with `error`, when it
// cannot be.
PH_EDITOR_API std::string save(const PhTimeline &motion,
                               const std::string &name, std::string &error);
// Into the trash.
PH_EDITOR_API bool remove(const std::string &id);

} // namespace PhOwnMotions
