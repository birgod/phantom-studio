#pragma once

#include "kinematics/PhWalkGround.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// Somebody in a crowd, on the ground (x and z).
struct PhWalker {
  PhVector2f at{0.0f, 0.0f};
  PhVector2f velocity{0.0f, 0.0f};
  float heading = 0.0f; // radians from +Z towards +X
  float radius = 0.3f;
  float speed = 1.3f; // as it likes to walk, metres a second
  // Where it goes by; none while it stands.
  const PhWalkGround::Way *way = nullptr;
  // How near to the end of that it is there.
  float arrive = 0.5f;
  bool isThere = false; // it is, and stands
};

// Somebody else, whom nobody in the crowd moves: those go out of the way.
struct PhCrowdStranger {
  PhVector2f at{0.0f, 0.0f};
  PhVector2f velocity{0.0f, 0.0f};
  float radius = 0.5f;
};

struct PhCrowdSettings {
  // How far ahead they see that they would meet, in seconds.
  float foresight = 2.0f;
  float acceleration = 4.0f; // metres a second, each second
  float turning = 360.0f;    // degrees a second
};

// Takes each of them a step further: where its way leads, as fast as it likes,
// but round the others, each of two doing half of it (ORCA, van den Berg and
// others 2011), and never through what is in the way. The same whatever number
// of threads works on it.
PH_API void phWalkCrowd(std::span<PhWalker> walkers,
                        std::span<const PhCrowdStranger> strangers,
                        const PhWalkGround &ground,
                        const PhCrowdSettings &settings, float seconds);
