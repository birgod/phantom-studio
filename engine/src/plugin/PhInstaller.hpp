#pragma once

#include "plugin/PhExportedApp.hpp"
#include "plugin/PhProgramFile.hpp"
#include "plugin/PhProgramSigning.hpp"
#include "reflection/PhApi.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// One program that puts an exported application onto a computer with Windows:
// into the user's programs, which takes no administrator, with an entry in the
// Start menu and one in the list of installed applications. A later one takes
// the place of an earlier one. What it removes is what it put there, file by
// file: whatever else is in the folder stays, and so do the application's
// settings, which are not in it.
struct PhInstaller {
  PhExportedApp app;
  std::string program;          // the application's, in `folder`
  std::filesystem::path folder; // what is installed
  std::filesystem::path file;   // the installer
  std::vector<PhProgramIcon> icon;
  std::optional<PhProgramSigner> signer;
};

// What an installer is called.
PH_API std::string phInstallerName(const PhExportedApp &app);

// NSIS's compiler on this machine, which makes it; empty when it has none.
PH_API std::string phFindInstallerMaker();

// What that is given. `icon` is an .ico file, or nothing.
PH_API std::string phInstallerScript(const PhInstaller &installer,
                                     const std::filesystem::path &icon);

// Makes it, signed when there is a signer. Returns the reason when it could
// not be made, empty otherwise.
PH_API std::string phMakeInstaller(const PhInstaller &installer,
                                   const std::string &maker);
