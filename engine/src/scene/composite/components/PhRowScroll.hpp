#pragma once

#include "math/PhRect.hpp"

#include <algorithm>

/**
 * @brief Rows that may be more than there is room for on a control
 *
 * How far down they are, in pixels. A finger that has moved more than
 * `kStill` since it pressed moves them; until then it may be a tap.
 */
struct PhRowScroll {
  static constexpr float kStill = 6.0f;

  float at = 0.0f;
  float content = 0.0f;
  float room = 0.0f;

  float most() const { return std::max(0.0f, content - room); }
  bool isNeeded() const { return most() > 0.5f; }
  // True when it is somewhere else for it.
  bool to(float where) {
    const float before = at;
    at = std::clamp(where, 0.0f, most());
    return at != before;
  }
  void measure(float content, float room) {
    this->content = content;
    this->room = std::max(0.0f, room);
    to(at);
  }
  // No further than it takes for all from `top` to `bottom` to be seen.
  bool show(float top, float bottom) {
    if (top < at)
      return to(top);
    return bottom > at + room ? to(bottom - room) : false;
  }
  // The bar beside them, in the room at `rows`.
  PhRectf bar(const PhRectf &rows) const {
    const float wide = 4.0f;
    const float high =
        std::max(std::min(24.0f, room), room * room / std::max(1.0f, content));
    const float along = most() > 0.0f ? at / most() : 0.0f;
    return {rows.x() + rows.width() - wide - 2.0f,
            rows.y() + (room - high) * along, wide, high};
  }
};
