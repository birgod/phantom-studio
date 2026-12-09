#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// A connected display (monitor), as enumerated from the OS. Used to place /
// fullscreen output windows on a chosen screen.
struct PhDisplayInfo {
  uint32_t id = 0; // SDL_DisplayID (0 is never a valid display)
  // What the screen calls itself -- its model, as a rule. Two of one model
  // answer to the same name.
  std::string name;
  // Where the screen is plugged in, in a form that outlives the run: the same
  // connector answers to the same value after a reboot. What tells two screens
  // of one model apart. Compared, never shown. Where the platform says nothing
  // of connectors, the screen's place on the desktop -- which on a rig nobody
  // rearranges holds just as well.
  std::string port;
  // The connector as a person calls it ("DisplayPort 2", "HDMI-A-1"), or empty
  // when the platform does not say.
  std::string portLabel;
  // What a list of screens shows: the name, and where a name is attached more
  // than once, which of them this is. Unique among the screens listed with it.
  std::string label;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  float refreshRate = 0.0f;
  bool primary = false;
  // Whether the screen shows HDR now -- on Windows, its HDR switch. Empty
  // where the platform does not say; there, an HDR swapchain being offered
  // is the only answer.
  std::optional<bool> hdr;
};

class PH_API PhDisplay {
public:
  // All connected displays in OS order. Empty if the video subsystem is down.
  static std::vector<PhDisplayInfo> list();
  // The primary display, or a default-constructed value if none.
  static PhDisplayInfo primary();

  // The screen a name and a port stand for among `displays`, or null.
  //
  // The port first, since it is what tells two screens of one model apart --
  // but only together with the name: a connector says where something is
  // plugged in, not what, and another projector on that cable is not the one
  // the show named. Then the name alone, which is the same screen moved to
  // another connector; of several that carry it, the first, as nothing else
  // says which.
  static const PhDisplayInfo *find(const std::vector<PhDisplayInfo> &displays,
                                   const std::string &name,
                                   const std::string &port);

  // Gives each display its label. Part of list(); public so the rule can be
  // checked without a desk of identical monitors.
  static void assignLabels(std::vector<PhDisplayInfo> &displays);
};
