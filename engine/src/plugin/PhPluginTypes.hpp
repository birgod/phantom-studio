#pragma once

#include "plugin/PhPluginManifest.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <vector>

// Why a plugin is, or is not, doing anything.
//
// Every value is a distinct answer to the question a person actually asks --
// "why is this plugin not working" -- so nothing is ever dropped from the list
// silently. The settings page and the MCP tools show these verbatim.
enum class PhPluginState {
  Discovered,   // manifest read, nothing decided yet
  Disabled,     // turned off, by settings or by this machine
  Unsupported,  // ships no binary for this platform
  Incompatible, // built against a different engine ABI
  Unresolved,   // a dependency is missing, disabled or the wrong version
  Failed,       // the library, its entry points or initialize() would not
  Loaded,       // library mapped and plugin constructed, not initialized yet
  Active,       // initialize() succeeded; the plugin is running
};

// What installing a .phplugin came to.
struct PH_API PhPluginInstall {
  bool succeeded = false;
  std::string id;
  // Where it was unpacked.
  std::string bundle;
  // A copy of it is running, and a mapped library cannot be replaced: the new
  // one waits beside it and takes its place on the next start.
  bool restartRequired = false;
  // For a person: why, when it failed; what became of it, when it did not.
  std::string message;
  // Neither yet, of one from the release (PhPluginServer::installReleased).
  bool downloading = false;
  // In bytes, of one from there; a total of 0 is not known.
  int64_t received = 0;
  int64_t total = 0;
};

// The readonly view of a plugin. Everything outside PhPluginServer -- the
// settings page, the About dialog's licenses, the MCP tools -- reads this
// rather than the server's internals, the way panels read
// PhSceneObjectDirectory rather than the scene.
struct PH_API PhPluginInfo {
  std::string id;
  std::string name;
  std::string version;
  std::string author;
  std::string description;
  std::string category;
  // Absolute path of the bundle, and of its icon when it ships one.
  std::string bundleDir;
  std::string icon;

  PhPluginState state = PhPluginState::Discovered;
  // Why, when state is not Active. Written for a person to read.
  std::string statusMessage;

  // "Python >=0.2, <0.4", "OpenCV (optional)" -- rendered as given.
  std::vector<std::string> depends;
  std::vector<PhPluginLicense> licenses;
  // Reflected types this plugin registered, as the registry has them. What lets
  // a scene report which plugin it needs.
  std::vector<std::string> providedTypes;

  // What the plugin would be if nothing had gone wrong: lets the settings page
  // show a toggle in the position the user chose, next to the reason it did
  // not take effect. True for one the project lists and for one a listed
  // plugin needs (neededBy).
  bool enabled = true;
  // The project does not list it, these plugins it lists need it.
  std::vector<std::string> neededBy;
  // Once loaded it stays until the process ends (PhPluginManifest::resident).
  bool resident = false;
  // It was turned off and still runs: it is unloaded when a project is opened
  // next (that one included).
  bool reopenRequired = false;
  // The next start changes something about it: it was turned off and cannot
  // leave the process (resident), or a new copy waits to take its place.
  bool restartRequired = false;

  bool isActive() const { return state == PhPluginState::Active; }
};
