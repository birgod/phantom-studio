#pragma once

// How much an editor view may leave out to keep up with a hand
// (PhMovingDetail). Of what goes out nothing ever is.
enum class PhViewQuality {
  // In full at rest; coarser while something moves in it, if it is late.
  Auto,
  // Always in full.
  High,
  // Always coarse, for a scene that is too much for the GPU.
  Fast,
};
