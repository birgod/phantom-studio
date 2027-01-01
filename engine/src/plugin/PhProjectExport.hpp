#pragma once

#include "plugin/PhExportedApp.hpp"
#include "plugin/PhMacApplication.hpp"
#include "plugin/PhProgramFile.hpp"
#include "plugin/PhProgramSigning.hpp"
#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Turns the open project into a folder that runs on its own: the runtime, the
// engine, the plugins the project uses and a copy of the project.
//
//   <folder>/<name>             the program: PhantomRuntime under the name and
//                               the icon of the application
//   <folder>/plugins/<id>/      only the plugins the project needs
//   <folder>/project.phpack     the project: its settings, scenes and assets
//   <folder>/project/           what of it cannot be packed, if any
//                               (PhProjectPack.hpp)
//   <folder>/../<name>.phkey    not in the folder, as it is not to be handed
//                               on with it: the key of the pack, when that is
//                               kept in a file of its own
//   <folder>/../<name>-<version>-setup.exe, .dmg or .tar.gz
//                               when asked for: the folder in one file to hand
//                               on, which installs it (PhInstaller.hpp,
//                               PhMacApplication.hpp, PhLinuxArchive.hpp)
//   <folder>/phantom-app.toml   what the application is (PhExportedApp)
//   <folder>/phantom-defaults.toml
//                               which hardware its outputs went to here
//   <folder>/credits.txt        whose works from asset sites are in it, if any
//
// On macOS an application is a bundle, <folder>/<name>.app, and all but the
// credits is in that (PhMacApplication.hpp).
//
// As a folder (PhExportForm::Folder), for a look at what is in it and for a
// machine run from a terminal, the program is PhantomRuntime itself, the
// settings are Phantom Studio's on that machine, all of the project is in
// project/, and in place of the two phantom-*.toml there is
//
//   <folder>/export.toml        what was shipped and why
//
// Which plugins: every type the project's files name, the codec that reads
// each asset's source file, the provider a property names (PhMeta::
// ProviderKind) or takes a name from (PhMeta::NamesFromProvider), what a type
// works through (PhMeta::UsesProviders), and the manifests' dependencies. One
// that is only for making things stays behind, and what it made is shipped
// (PhPluginManifest::exportShips). PhExportSettings adds and removes by id for
// what none of that sees.
//
// What is in the project from asset sites under a licence that asks that nobody
// can take it out (PhAssetOrigin::isProtected) goes only into an application
// whose pack is encrypted, and which cannot be looked into over MCP. A folder
// says that it is not to be handed on. What allows no commercial use
// (PhAssetOrigin::isNonCommercial) is exported, and the report names it.

enum class PhExportForm {
  // A program of its own, to give to someone.
  Application,
  // The runtime and the project beside it, to try and to look into.
  Folder,
};

// What is in the pack is encrypted with a key made for it. The application
// needs that to run, so that where it is decides against whom it helps.
enum class PhExportEncryption {
  None,
  // In the program, which runs anywhere as it is. Keeps out who looks into its
  // files, not who takes the program apart.
  KeyInProgram,
  // In a file that is given only to the machines it is to run on. Without it
  // nobody can read the pack, and the application does not start.
  KeyInFile,
};

// What an export is made as and what goes with it. Project scope: the same
// project ships the same from any machine.
class PH_API PhExportSettings : public PhSettings {
public:
  PhExportForm form = PhExportForm::Application;
  // Of the application. The name is the project's when empty; the icon is a
  // picture (assets://icon.png) or an .ico.
  std::string name;
  std::string company;
  std::string version = "1.0";
  std::string icon;
  // Which hardware this machine has its outputs and its sound on goes along,
  // as what a machine the application is new to begins with.
  bool carriesOutputs = true;
  // The project in one file, not as a folder anyone can look into.
  bool packs = true;
  PhExportEncryption encryption = PhExportEncryption::KeyInProgram;
  // The pictures of surfaces in it as the GPU takes them (PhTextureCompression
  // says otherwise for one).
  bool compressTextures = true;
  // PhExportedApp::remoteManagement and siteSetup.
  bool remoteManagement = false;
  bool siteSetup = true;

  // Of an application: whether there is one file more that installs it, and
  // whether it is signed (PhSigningSettings, which this machine has).
  bool installer = false;
  bool isSigned = false;

  // Plugins the export ships whatever it finds (include) or never (exclude).
  std::vector<std::string> include;
  std::vector<std::string> exclude;

  // The plugins there are, for a dropdown.
  std::string pluginOptions() const;
};

struct PH_API PhExportPlugin {
  std::string id;
  // The bundle that is copied.
  std::string bundle;
  // Where it was found to be needed, a few at most: "assets/Show.scene:
  // PhysicsWorldComponent3d uses physics 'jolt'".
  std::vector<std::string> reasons;
  // What it made in the project on this machine and needs at run time
  // (PhPluginManifest::exportFiles), relative to the project: copied there.
  std::vector<std::string> files;
};

struct PH_API PhExportReport {
  // False when there were errors; nothing is written then.
  bool succeeded = false;
  // The project exported, and where to.
  std::string project;
  std::string folder;
  PhExportForm form = PhExportForm::Application;
  // What in the folder is started: a file, or a bundle on macOS.
  std::string program;
  // Of an application.
  PhExportedApp app;
  std::vector<PhProgramIcon> icon;
  std::string userDefaults; // the text of that file; empty for none
  std::optional<PhProgramSigner> signer;
  PhMacSigning macSigning;    // the same on macOS, where it always is
  std::string installerMaker; // what makes the installer; empty for none
  std::vector<PhExportPlugin> plugins;
  // Installed plugins that are not shipped.
  std::vector<std::string> leftOut;
  // What those made in the project for it to run on without them
  // (PhPluginManifest::exportShips), relative to the project: copied there.
  std::vector<std::string> files;
  // The assets whose licence asks that nobody can take them out
  // (PhAssetOrigin::isProtected), relative to the project.
  std::vector<std::string> protectedAssets;
  // Those whose licence allows no commercial use
  // (PhAssetOrigin::isNonCommercial), relative to the project.
  std::vector<std::string> nonCommercialAssets;
  // Files from outside the project that were copied in.
  std::vector<std::string> copied;
  // Whether the project is to be packed, how many of its files then were, and
  // which stay beside the pack.
  bool packs = false;
  bool compressTextures = false;
  PhExportEncryption encryption = PhExportEncryption::None; // of the pack
  // The file its key is in, when that is one of its own. The same one again
  // when it was there already, so that machines that have it go on.
  std::string keyFile;
  // The installer, when there is one.
  std::string installer;
  int64_t packed = 0;
  std::vector<std::string> loose;
  // How many pictures were compressed for the GPU, and what is not shipped as
  // only models were read from it.
  int64_t compressed = 0;
  std::vector<std::string> inModels;
  std::vector<std::string> warnings;
  std::vector<std::string> errors;
  int64_t bytes = 0;
};

// What exporting the open project would ship, without writing anything. On
// the thread the engine runs on: it asks the servers.
PH_API PhExportReport phPlanExport();

// Writes what a plan says into `folder`, which must be empty, absent, or an
// earlier export (it is replaced). Only files: any thread, so a window can
// stay responsive while hundreds of megabytes are copied. Reads the project
// as saved.
PH_API PhExportReport phWriteExport(PhExportReport plan,
                                    const std::string &folder);

// Both, one after the other.
PH_API PhExportReport phExportProject(const std::string &folder);
