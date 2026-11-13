#pragma once

#include <PhSettings.hpp>
#include <string>
#include <vector>

// How the editor comes up when it opens this project at launch.
enum class PhStartupMode {
  Editor, // the editor's windows, as always
  Tray,   // straight into the system tray, the outputs running (PhTrayMode)
};

// What the editor does on starting with this project.
//
// Project scope: whether a project is a show that should come up on its own
// is a decision about the project -- the machine it is installed on runs it,
// whoever logs in. Editor domain: it is the editor's windows it hides.
//
// Only at launch, and only for the project opened then: opening a project
// from the File menu is someone at the desk asking to work on it. `--editor`
// on the command line overrides it for one run, `--tray` asks for the tray
// whatever the project says.
class PhStartupSettings : public PhSettings {
public:
  PhStartupMode mode = PhStartupMode::Editor;
  // The scenes a show opens at launch, by where they are in the project
  // (assets://Show.asset), on top of whatever the session reopens. The session
  // is where the editor was left on this machine -- lost with the machine, or
  // when a power cut takes the file with it -- so a show that has to come up
  // on its own says what it runs here, in the project, committed.
  std::vector<std::string> scenes;
};
