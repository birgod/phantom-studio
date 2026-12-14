#pragma once

#include <settings/PhSettings.hpp>

// What the editor shows when it starts.
enum class PhEditorLaunch {
  Home,        // nothing open: Home, to make, open or pick a project
  LastProject, // the project open last, where it was left
};

// How the editor starts for you.
//
// User scope: whether to land on Home or straight back in the last project
// is how one person likes to work, not something a project decides. A show
// machine (a project that starts in the tray, PhStartupSettings) is started
// with LastProject, or with --tray, which always opens the last project.
class PhEditorLaunchSettings : public PhSettings {
public:
  PhEditorLaunch open = PhEditorLaunch::Home;
};
