#pragma once

#include "device/screen/PhScreenPicture.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>

// When a capture gives out the picture it holds: as soon as there is another
// one, or another crop of the same, but no more often than it may. The last of
// several is given out when it is due, not when the next one comes: on a screen
// that has come to rest there is none.
class PH_API PhScreenPacing {
public:
  // It holds another picture, or none any more.
  void holds();
  void holdsNone();

  void setCrop(const PhScreenCrop &crop);
  const PhScreenCrop &crop() const { return _crop; }
  void setMaxRate(double perSecond); // 0 is as many as come

  // How much of `budget` may be waited for the system.
  std::chrono::milliseconds wait(std::chrono::milliseconds budget) const;
  // Whether what it holds is to be given out now; it has been, after that.
  bool take();

private:
  PhScreenCrop _crop;
  bool _held = false;
  bool _fresh = false; // what is held has not been given out like this
  int64_t _given = 0, _apart = 0;
};
