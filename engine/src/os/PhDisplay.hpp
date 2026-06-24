#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <string>
#include <vector>

// A connected display (monitor), as enumerated from the OS. Used to place /
// fullscreen output windows on a chosen screen.
struct PhDisplayInfo {
  uint32_t id = 0; // SDL_DisplayID (0 is never a valid display)
  std::string name;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  float refreshRate = 0.0f;
  bool primary = false;
};

class PH_API PhDisplay {
public:
  // All connected displays in OS order. Empty if the video subsystem is down.
  static std::vector<PhDisplayInfo> list();
  // The primary display, or a default-constructed value if none.
  static PhDisplayInfo primary();
};
