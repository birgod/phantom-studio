#pragma once

#include <algorithm>
#include <cmath>

// Keeping something that plays with a clock elsewhere: how far it is off, and
// what to move it by so that nobody sees or hears it. A single look says little
// -- a mix clock moves by the block, a packet is late -- so it goes by what
// many come to.
class PhDrift {
public:
  // Further off than this it is to be put where it belongs instead.
  static constexpr double kFarOff = 0.05;

  // It is `off` seconds ahead now, `elapsed` seconds after the last look. What
  // to move it by, at most a two hundredth of the time that went by.
  double settle(double off, double elapsed) {
    elapsed = std::clamp(elapsed, 0.0, 1.0);
    _off =
        _isKnown ? _off + (off - _off) * std::min(1.0, elapsed / kOver) : off;
    _isKnown = true;
    if (std::abs(_off) > kLetBe)
      _isMoving = true;
    else if (std::abs(_off) < kThere)
      _isMoving = false;
    if (!_isMoving)
      return 0.0;
    const double most = elapsed * 0.005;
    const double move = std::clamp(-_off, -most, most);
    _off += move;
    return move;
  }
  double off() const { return _off; }
  bool isFarOff() const { return std::abs(_off) > kFarOff; }
  void reset() { *this = {}; }

private:
  static constexpr double kOver = 0.5;
  static constexpr double kLetBe = 0.002;
  static constexpr double kThere = 0.0003;

  double _off = 0.0;
  bool _isKnown = false;
  bool _isMoving = false;
};
