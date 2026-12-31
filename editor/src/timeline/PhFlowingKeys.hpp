#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhKeyEdits.hpp"
#include <animation/PhTimeline.hpp>

#include <optional>

// Two keys that something flows between, round after round, to the end of what
// plays them: that is kept with the keys (PhReplaced), and where the end is
// another one after an edit they go there. When it plays again all is where it
// was, so that it flows on. Once somebody changes one of the keys by itself
// they are keys as any others, and stay.
namespace PhFlowingKeys {

// How far it goes with `left` seconds to the end, and in how many: whole rounds
// from how it is where the timeline begins, which it is `past` already, as near
// as that comes to the usual speed, and at least half of one. For one round
// where little is left. `round` is how far one goes, less than 0 to go back.
struct Way {
  double seconds;
  double by;
};
PH_EDITOR_API Way wayFor(double round, double left, double past);

// Keeps that the keys at `begin` and `end` of a property, the only ones there,
// are such ones.
PH_EDITOR_API void note(PhAnimationTrack &property, double begin, double end,
                        double round);
struct Flow {
  double begin;
  double end;
  double round;
};
// Those of a property that are as they were put; nothing where there are none,
// or where keys come after them.
PH_EDITOR_API std::optional<Flow> of(const PhAnimationTrack &property);

// Has them be keys as any others.
PH_EDITOR_API void forget(PhAnimationTrack &property);

// Has all of them end where the timeline does: where its length says, or else
// all but these. In a clip that has a length of its own they end with that.
// `keys` are then where they are. False where they do already.
PH_EDITOR_API bool fit(PhTimeline &timeline, PhKeyEdits::Keys *keys = nullptr);

} // namespace PhFlowingKeys
