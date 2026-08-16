#pragma once

#include "PhApi.hpp"
#include "PhOutputConfig.hpp"
#include "PhSettings.hpp"
#include <string>
#include <vector>

// Where this machine's outputs actually go, and whether they are going at all.
//
// Never committed: a display index is true of one computer, and the same
// project opened elsewhere must be free to answer differently.
//
// What each screen shows is not here -- that is the output scene, which is a
// project asset. Nor is there a setting naming which output scene is active: a
// project can hold several profiles and the one you open is the one that goes
// out. Which venue this machine is at is exactly the kind of fact this file
// exists for, and the session already records which scenes are open.
class PH_API PhOutputBindings : public PhSettings {
public:
  // Master switch. Opening a profile to look at it should not have to light up
  // the real projectors, and during a show there has to be one place to stop
  // everything. Per machine, like everything else here.
  bool outputEnabled = true;

  std::vector<PhOutputBinding> bindings;

  void applied() override;

  // The binding for a screen node id, or a default one when the machine has not
  // been told (which is a legitimate answer: primary display, windowed).
  PhOutputBinding forOutput(const std::string &nodeId) const;
};
