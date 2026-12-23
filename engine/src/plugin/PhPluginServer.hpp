#pragma once

#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "plugin/PhPluginCatalog.hpp"
#include "plugin/PhPluginManifest.hpp"
#include "plugin/PhPluginTypes.hpp"
#include "plugin/PhProjectExport.hpp"
#include "reflection/PhApi.hpp"
#include "PhEngineConfig.hpp"

#include <memory>
#include <string>
#include <vector>

class PhPlugin;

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
};

// What PhPluginServer tells once the plugins have followed the settings, on the
// main thread.
struct PH_API PhPluginsChangedEvent {
  // Ids of the ones that began to run.
  std::vector<std::string> started;
  // Ids of the ones unloaded, the project no longer using them.
  std::vector<std::string> stopped;
  // Ids of the ones still running whose types stopped being offered, the
  // project not using them, or are offered again (PhTypeRegistry::isOffered).
  std::vector<std::string> offeringChanged;
};

// Told just before plugins a project does not use are unloaded, on the main
// thread: what holds anything of theirs -- an editor module, a script
// binding of one of their types -- lets go of it now, while their code is
// still there.
struct PH_API PhPluginsStoppingEvent {
  std::vector<std::string> plugins;
  // The reflected types they registered, about to leave the registry.
  std::vector<std::string> types;
};

// A plugin a project uses that cannot run here, or not in the version it needs.
struct PH_API PhMissingPlugin {
  std::string id;
  // The plugins the project lists that need it; empty when it lists it.
  std::vector<std::string> neededBy;
  // Not on this machine at all: installing it is the answer.
  bool notInstalled = false;
  // Here in a version that does not fit, and one that does can be installed
  // over it.
  bool outdated = false;
  // The versions that fit, as PhPluginManifest::satisfies reads them; empty for
  // any.
  std::string range;
  // For a person: why it cannot run, or not as the project needs it.
  std::string reason;
};

// Discovers plugin bundles, resolves what can run, and drives their lifecycle.
//
// A plugin is a directory with a plugin.toml, not a bare shared object: the
// manifest is readable without mapping anything, which is what lets platform
// selection, enablement, ABI and dependencies all be decided before a single
// line of plugin code runs. See PLUGIN_DESIGN.md.
//
//   discover  read every manifest under a search root. Nothing is mapped.
//   resolve   settle each plugin's state and order the survivors by dependency
//   load      map libraries in that order and construct the plugins
//   init      call PhPlugin::initialize()
//
// PhEngine runs the first three before any subsystem initializes -- the
// modules' PH_REGISTRATION has to have run so plugin types and settings
// sections are in the registry while the servers start up -- and the fourth
// after all of them are up, so a plugin registering into a server always finds
// it ready.
//
// Which plugins run is the open project's (PhPluginSettings.enabled, and what
// those need). One it turns on runs at once. One it stops using runs on until
// a project is opened, because what is alive may be made of its code; as a
// project opens -- the last one's scenes and assets gone, none of its own yet
// -- whatever it does not use is unloaded (applyProjectSettings). A resident
// plugin stays until the process ends. With no project open the engine starts
// every plugin it finds, as a tool or a test expects.
//
// Teardown mirrors it: every plugin finalizes before the first
// subsystem does, and the libraries stay mapped until the very end, because
// plugin-owned objects must not outlive the code that defines them.
//
// Nothing is ever dropped silently. A plugin that cannot run keeps its entry
// with the reason, so the settings page can say why.
class PH_API PhPluginServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // config.safeMode / config.disabledPlugins: the recovery switches, which
  // answer to nothing else.
  explicit PhPluginServer(const PhEngineConfig &config = {});
  ~PhPluginServer() override;

  // Delete copy/move to avoid DLL boundary issues
  PhPluginServer(const PhPluginServer &) = delete;
  PhPluginServer &operator=(const PhPluginServer &) = delete;
  PhPluginServer(PhPluginServer &&) = delete;
  PhPluginServer &operator=(PhPluginServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  // Reads the manifest of every bundle directly under `rootPath`. Call once per
  // search root, in precedence order: the first root to claim an id keeps it,
  // and the shadowed bundle is logged rather than resolved by comparing
  // versions, which nobody could predict.
  void discoverPlugins(const std::string &rootPath);

  // Resolves states, orders by dependency, and maps every plugin that survives.
  // A plugin already loaded is left alone, whatever the settings say now.
  void loadDiscoveredPlugins();

  // Loads and starts what the settings have come to ask for. Called for a
  // change of them. What they no longer ask for keeps running
  // (PhPluginInfo::reopenRequired).
  void applySettings();
  // The same, and unloads what the open project does not use. By PhEngine as
  // a project opens, when nothing of the last project and nothing yet of this
  // one is alive.
  void applyProjectSettings();
  // After applySettings(), whoever called it.
  PhSignal<PhPluginsChangedEvent> &changed();
  // Before plugins are unloaded, while their code is still mapped.
  PhSignal<PhPluginsStoppingEvent> &stopping();

  // A project whose settings predate PhPluginSettings.enabled gets the list
  // from what it is found to use (the export's scan of its files), written
  // into its settings; then what it does not use goes. By PhEngine once the
  // project's assets are in. False when it was not such a project.
  bool adoptLegacyProject();

  // Whether the open project uses it: lists it, or lists one that needs it.
  bool isUsedByProject(const std::string &id) const;
  // Whether it runs on without being used: what it gave is there and no longer
  // offered.
  bool isSetAside(const std::string &id) const;

  // What a project uses that cannot run here: not installed, or installed and
  // not runnable (another platform, held back, kept off on this machine). From
  // its file, so before it is opened. Empty for a project that predates the
  // list: it does not say.
  std::vector<PhMissingPlugin> missingFor(const std::string &project) const;

  // discoverPlugins() + loadDiscoveredPlugins(), for a single-root caller.
  // Everything found there runs, whatever a project says: it was asked for
  // by path.
  void loadPluginsFromDirectory(const std::string &rootPath);

  // Discovers, resolves and loads one bundle by path, whatever a project says.
  std::shared_ptr<PhPlugin> loadBundle(const std::string &bundleDir);
  // The same, and of those beside it only what it needs: for a process started
  // for that one alone.
  std::shared_ptr<PhPlugin> loadOnly(const std::string &bundleDir);

  // Unpacks a .phplugin into local://plugins and loads it, as enabling one
  // does. Fails when the archive is not one bundle, has no binary for this
  // platform, or names a plugin the application itself ships.
  PhPluginInstall install(const std::string &archive);

  // What this build's release offers for this platform, and installs one of
  // them by id: downloaded, checked against the list's SHA-256, installed as
  // install() does. Both wait on the network; a window calls the
  // phFetchPluginCatalog / phDownloadPluginOffer pair off its thread instead.
  PhPluginCatalog releasedPlugins() const;
  PhPluginInstall installReleased(const std::string &id);

  // Moves into place what install() could not replace while it was running.
  // Before local://plugins is discovered.
  void applyPendingInstalls();

  // Finalizes the plugin (if it was initialized) and unmaps its libraries.
  void unloadPlugin(const std::string &id);

  // Initializes every loaded-but-uninitialized plugin, in dependency order. A
  // plugin whose initialize() fails is left mapped but inert: its types are
  // already in the registry and unmapping would leave them dangling.
  void initializePlugins();

  // Finalizes every initialized plugin in reverse order. Called before any
  // subsystem finalizes; safe to call more than once.
  void finalizePlugins();

  size_t loadedPluginCount() const;
  bool isLoaded(const std::string &id) const;

  // Every plugin discovered, whatever became of it, in load order. The read
  // side the settings page, the licenses list and the MCP tools all go through.
  const std::vector<PhPluginInfo> &plugins() const;
  const PhPluginInfo *pluginInfo(const std::string &id) const;

  // The manifest of a discovered plugin, or null.
  const PhPluginManifest *manifestOf(const std::string &id) const;

  // Absolute path of a discovered plugin's bundle directory, or empty.
  std::string bundleDir(const std::string &id) const;

  // Verbatim TOML of one [extensions.<name>] table of a plugin. The engine
  // never reads these; PhantomPython reads "python", an ML plugin its own.
  std::string extension(const std::string &id, const std::string &name) const;

  // Which plugin registered a reflected type, or empty for the engine's own.
  //
  // The registry's own answer (PhTypeInfo::owner). This is what lets a scene
  // say which plugin it needs rather than making someone maintain that list by
  // hand.
  // Answers for plugins that are not loaded too, from a map remembered across
  // runs (cache://plugins/types.toml). That is the case worth answering: a
  // scene referring to a type nobody registered is exactly when someone needs
  // to be told which plugin is missing.
  std::string pluginForType(const std::string &typeName) const;

  // The open project as a folder that runs on its own (PhProjectExport):
  // what it would ship, and the export itself.
  PhExportReport planExport() const;
  PhExportReport exportProject(const std::string &folder);
  // Reflected type names a plugin registered, sorted.
  std::vector<std::string> typesOf(const std::string &pluginId) const;
};
