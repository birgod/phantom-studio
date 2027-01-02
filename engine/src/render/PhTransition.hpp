#pragma once

#include <cstdint>

// How one picture replaces another.
//
// Its own header because the switcher that authors it and the renderer that
// draws it both need the name, and neither should pull in the other.
enum class PhTransition : int32_t {
  // At once. No second picture is ever drawn.
  Cut = 0,
  // Mixed over the duration.
  Crossfade = 1,
  // Grain by grain, in no order.
  Dissolve = 2,
  // Behind an edge that crosses the picture.
  Wipe = 3,
  // The new one comes in over the old.
  Slide = 4,
  // The new one comes in and the old goes out before it.
  Push = 5,
  // Behind a circle that opens from the middle.
  Iris = 6,
  // Through a colour in between.
  Dip = 7,
  // Where another picture is dark first, and where it is bright last.
  Pattern = 8,
  // Square by square, each opening from its middle, one after the other the way
  // the angle says.
  Tiles = 9,
  // Through the old one, which grows, into the new, which has come from afar.
  Zoom = 10,
  // The same, turning.
  Spin = 11,
  // The old one goes off to a point, or reversed, the new one comes from there.
  Shrink = 12,
  // Colour by colour of the old one, red first, and what is grey last.
  Hue = 13,
};

// What there is to choose of each: a way it goes, a width of the edge between
// the two, and whether it can be had the other way round.
constexpr bool phTransitionHasAngle(PhTransition kind) {
  return kind == PhTransition::Wipe || kind == PhTransition::Slide ||
         kind == PhTransition::Push || kind == PhTransition::Tiles;
}
constexpr bool phTransitionHasEdge(PhTransition kind) {
  return kind == PhTransition::Wipe || kind == PhTransition::Iris ||
         kind == PhTransition::Dissolve || kind == PhTransition::Pattern ||
         kind == PhTransition::Tiles || kind == PhTransition::Hue;
}
constexpr bool phTransitionHasReverse(PhTransition kind) {
  return phTransitionHasEdge(kind) || kind == PhTransition::Zoom ||
         kind == PhTransition::Spin || kind == PhTransition::Shrink;
}
