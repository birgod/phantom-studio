#pragma once

#include "common/PhEditorApi.hpp"
#include <animation/PhAnimationTrack.hpp>

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

// What was put among the keys of a property and can be taken off it again, as
// what those were is kept (PhReplacedKeys). It can for as long as nobody
// changed a key of it; of two, one upon the other, the last one first.
namespace PhReplaced {

// Keeps what the keys were `before` something was put there, which goes from
// `begin` to `end`; `way` is PhReplacedKeys'.
PH_EDITOR_API void keep(PhAnimationTrack &property,
                        const std::vector<PhAnimationChannel> &before,
                        std::string by, double begin, double end,
                        std::vector<double> way = {});

// Keeps only that the keys from `begin` to `end` are those of `by`: it cannot
// be taken off, but is known for as long as they are those keys, or whoever
// changes one says so (PhMotionPresets::follow).
PH_EDITOR_API void note(PhAnimationTrack &property, std::string by,
                        double begin, double end, std::vector<double> way,
                        std::vector<double> rest);
// Has one that is noted be of the keys there are now from its `begin` to its
// `end`.
PH_EDITOR_API void renew(const PhAnimationTrack &property,
                         PhReplacedKeys &what);

// Whether that one can be taken off, when it is as it was put.
PH_EDITOR_API bool isKept(const PhReplacedKeys &what);

// Whether that one is as it was put.
PH_EDITOR_API bool isAsPut(const PhAnimationTrack &property,
                           const PhReplacedKeys &what);

// Has the keys as they were without the one of that number, which is as it was
// put. A property that had none is empty then. One that is only noted is
// forgotten, and its keys stay.
PH_EDITOR_API void takeOff(PhAnimationTrack &property, size_t index);

// Those of a property whose keys from `from` up to `to` go where `where` says,
// with slopes `rate` times as steep, as `moved` has them: what they replaced
// goes along. The others are as they were.
PH_EDITOR_API std::vector<PhReplacedKeys>
carried(const PhAnimationTrack &property, const PhAnimationTrack &moved,
        double from, double to, double rate,
        const std::function<double(double)> &where);

// Forgets those that cannot be taken off any more, whatever else is.
PH_EDITOR_API void forget(PhAnimationTrack &property);

} // namespace PhReplaced