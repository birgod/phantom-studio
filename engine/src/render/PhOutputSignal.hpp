#pragma once

#include <cstdint>

// What of a layer goes out. A canvas with a transparent background holds its
// picture premultiplied: the colour already scaled by how much it covers. An
// external keyer takes that apart into two signals on two cables, and lays them
// over its own programme as fill + (1 - key) * programme.
enum class PhOutputSignal : uint8_t {
  Picture,      // as it is
  Fill,         // the colour as held, opaque: a "shaped" fill, what a keyer
                // set to additive or premultiplied takes
  UnshapedFill, // the colour before it was scaled, for a keyer that scales it
  Key,          // how much covers, as grey
};
