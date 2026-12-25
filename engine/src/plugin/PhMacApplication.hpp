#pragma once

#include "plugin/PhExportedApp.hpp"
#include "plugin/PhProgramFile.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// What makes a folder an application of macOS, a bundle:
//
//   <name>.app/Contents/Info.plist       phMacInfo
//                       MacOS/           its program
//                       Frameworks/      the engine
//                       Resources/       exe://: the project, the plugins, the
//                                        shaders and its icon
//
// and what hands it on: a signature, Apple's word that it is harmless, and a
// disk image to drag it out of. The texts and pictures are made anywhere; what
// signs and makes images is macOS's own and runs there.

// With what one is signed. Without a certificate it is by nobody in particular,
// which a Mac asks for before it runs anything; whoever downloads it then has
// to allow it by hand.
struct PhMacSigning {
  std::string identity = "-"; // a "Developer ID Application: ..."
  // The profile notarytool keeps the account in; not notarized when empty.
  std::string notary;

  bool isForOthers() const { return identity != "-"; }
};

// The text of its Info.plist. `icon` is the name of the file in Resources, and
// `minimumSystem` the oldest macOS it runs on; what is empty is not in it.
PH_API std::string phMacInfo(const PhExportedApp &app, const std::string &icon,
                             const std::string &minimumSystem);
// The oldest macOS that one asks for; empty when it does not say.
PH_API std::string phMinimumSystemOf(const std::string &info);

// An .icns of the pictures, which are PNGs; empty when it takes none of them.
PH_API std::vector<uint8_t>
phMacIcon(const std::vector<PhProgramIcon> &pictures);

// Each returns the reason when it could not be done, empty otherwise.
//
// Signs all there is to sign in a bundle that is finished.
PH_API std::string phSignMacApplication(const std::filesystem::path &bundle,
                                        const PhMacSigning &signing);
// Has Apple look at a bundle or an image, which takes minutes, and fastens its
// word to that.
PH_API std::string phNotarize(const std::filesystem::path &file,
                              const PhMacSigning &signing);
// An image with what is in `folder` and a way into Applications, signed when
// the application is.
PH_API std::string phMakeDiskImage(const std::filesystem::path &folder,
                                   const std::filesystem::path &file,
                                   const std::string &name,
                                   const PhMacSigning &signing);
