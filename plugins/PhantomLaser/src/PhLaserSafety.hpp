#pragma once

#include "PhLaserPlan.hpp"

#include <cstddef>
#include <vector>

// A part of what the projector reaches that no light may go to: its middle and
// its size, from -1 to 1 as the projector has them, however the picture lies.
struct PhLaserZone {
  PhVector2f position{0.0f, 0.0f};
  PhVector2f size{0.5f, 0.5f};

  bool touches(const PhVector2f &from, const PhVector2f &to) const;
  bool operator==(const PhLaserZone &) const = default;
};

struct PhLaserLimits {
  float brightness = 1.0f; // of all light, 0 to 1
  std::vector<PhLaserZone> zones;
  // After so many lit points in one place it is dark until the beam goes on; 0
  // lets it stand.
  size_t mostStanding = 0;
  // How many points the light comes after the place it is for.
  int colorDelay = 0;

  bool operator==(const PhLaserLimits &) const = default;
};

// The last thing every point goes through on its way to a projector, one after
// the other: whatever the picture is, what this takes out does not get there.
// It is no measure of what an eye can bear, and no emergency stop.
class PhLaserSafety {
public:
  // How far a beam goes that is not standing.
  static constexpr float Standing = 0.01f;

  void setLimits(PhLaserLimits limits);
  // What is sent for `point`.
  PhLaserPoint pass(const PhLaserPoint &point);
  // The beam is at rest in the middle, and dark.
  void restart();

  // Lit points since it began that were made dark for standing.
  size_t stopped() const { return _stopped; }

private:
  PhLaserLimits _limits;
  std::vector<PhLaserPoint> _delayed; // a ring, of their light
  size_t _next = 0;
  PhVector2f _at{0.0f, 0.0f};
  PhVector2f _stands{0.0f, 0.0f};
  size_t _standing = 0;
  int _forbidden = 0; // so many points more after a zone
  size_t _stopped = 0;
};
