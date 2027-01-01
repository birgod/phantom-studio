#pragma once

#include <settings/PhSettings.hpp>

#include <string>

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
  // The workbench the editor shows whenever it opens this project, by id
  // ("<plugin>.<id>" for a plugin's); empty, or one that is not there, is the
  // one of docked panels last worked in. A template made for a plugin's
  // workbench says it here.
  std::string workbench;
  // The workbenches there are, for a dropdown.
  std::string workbenchOptions() const;
  // The scenes it opens are the project's (PhLaunchSettings), the runtime's
  // as much as the editor's.
};
