#pragma once

#include "plugin/PhExportedApp.hpp"
#include "reflection/PhApi.hpp"

#include <filesystem>
#include <string>

// An exported application in one file for Linux: an archive of its folder, with
// a script in it that installs it for the user who runs that, with an entry in
// the menu of the desktop. As the installer for Windows does (PhInstaller): a
// later one takes the place of an earlier one, and what is removed is what was
// put there.

// The files in the folder of an application that are for that.
inline constexpr const char *kPhInstallScript = "install.sh";
inline constexpr const char *kPhInstallIcon = "icon.png";

// The text of that script. `program` is the application's, in the folder the
// script is in; `hasIcon` whether its icon is there.
PH_API std::string phInstallScript(const PhExportedApp &app,
                                   const std::string &program, bool hasIcon);

// Packs the folder, under its own name, into a .tar.gz. Returns the reason
// when it could not be done, empty otherwise.
PH_API std::string phMakeArchive(const std::filesystem::path &folder,
                                 const std::filesystem::path &file,
                                 const std::string &tar);
