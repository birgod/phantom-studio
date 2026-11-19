#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

// How much decoded content (pictures, sounds, point clouds, model sessions)
// may stay in memory with nothing using it. Per machine: what fits is a
// property of the computer, not of the project.
class PH_API PhResourceSettings : public PhSettings {
public:
  // In megabytes; 0 = a quarter of this machine's memory. Past it, content no
  // scene or panel holds is let go, the longest unused first, and read again
  // when something takes it up.
  int memoryBudgetMb = 0;
};
