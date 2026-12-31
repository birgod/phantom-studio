#pragma once

#include <cstdint>

// Of a view's masks (PhViewPasses::mark), what is drawn now: what covers a
// point in part is there in as many of the pictures as that is of all
// (shader/mark_share.hlsli).
struct PhMark {
  // For `picture`, in place of one of several: by a pattern that has each share
  // once in any three by three pixels, as a shadow map is looked at. What is
  // read of it as a float holds it.
  static constexpr uint32_t kByPattern = 1u << 24;

  uint32_t picture = 0; // which of them, counted
  uint32_t thing = 0;   // whose turn it is, to tell it from those behind it
};
