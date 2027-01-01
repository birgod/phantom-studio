#pragma once

#include "settings/PhSettings.hpp"

#include <string>
#include <vector>

// What a project runs when it is started: the scenes it opens, by where they
// are in the project (assets://Show.asset).
//
// Project scope: a show that comes up on its own says what it runs in the
// project, committed, so a machine that loses its own files still opens them.
// Runtime domain: the runtime (PhantomRuntime) opens them with no editor at
// all, and the editor opens them too when it starts with the project.
class PH_API PhLaunchSettings : public PhSettings {
public:
  std::vector<std::string> scenes;

  // The project's scenes, for a dropdown.
  std::string sceneOptions() const;
};
