#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionSteps.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhComponent;
class PhObject;
class PhScene;

// Has a prefab that was made to come and go, as the titles of the library are,
// do so: ordinary keys of its control called "shown", from 0, where there is
// nothing of it, to 1. How it comes is the prefab's own.
namespace PhPartMotions {

using PhMotionSteps::Placed;

inline constexpr const char *kShown = "shown";

struct Motion {
  const char *id;
  const char *name;
  PhMotionPresets::Kind kind;
  double seconds;
};
PH_EDITOR_API std::span<const Motion> all();
PH_EDITOR_API const Motion *find(std::string_view id);

// The component of the node that shows such a prefab; null where there is none.
PH_EDITOR_API PhComponent *partOf(PhObject &object);

// The motion for each of the objects that takes it, keyed at `time` of what
// `owner` plays.
PH_EDITOR_API Placed placed(PhScene &scene, PhObject *owner,
                            const std::vector<std::string> &objectIds,
                            const Motion &motion, double time,
                            const std::string &name);

} // namespace PhPartMotions
