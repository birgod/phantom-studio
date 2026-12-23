#pragma once

#include <settings/PhSettings.hpp>

// What the bar along the window's foot shows (PhStatusBarModel).
//
// User scope: what someone wants in view while they work is theirs, whatever
// project is open.
class PhStatusBarSettings : public PhSettings {
public:
  bool visible = true;
  bool showProblems = true;
  bool showWork = true;
  bool showScene = true;
  bool showOutputs = true;
  bool showMemory = true;
};
