#pragma once

#include "common/PhEditorApi.hpp"
#include <animation/PhAnimationTrack.hpp>

#include <cstddef>
#include <string>
#include <vector>

// What was put among the keys of a property and can be taken off it again, as
// what those were is kept (PhReplacedKeys). It can for as long as nobody
// changed a key of it; of two, one upon the other, the last one first.
namespace PhReplaced {

// Keeps what the keys were `before` something was put there, which goes from
// `begin` to `end`.
PH_EDITOR_API void keep(PhAnimationTrack &property,
                        const std::vector<PhAnimationChannel> &before,
                        std::string by, double begin, double end);

// Whether that one is as it was put.
PH_EDITOR_API bool isAsPut(const PhAnimationTrack &property,
                           const PhReplacedKeys &what);

// Has the keys as they were without the one of that number, which is as it was
// put. A property that had none is empty then.
PH_EDITOR_API void takeOff(PhAnimationTrack &property, size_t index);

// Forgets those that cannot be taken off any more, whatever else is.
PH_EDITOR_API void forget(PhAnimationTrack &property);

} // namespace PhReplaced