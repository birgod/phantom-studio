#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhPluginManifest.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <string>
#include <vector>

class PhPlugin;

// Discovers plugin bundles and drives their lifecycle.
//
// A plugin is a directory with a plugin.toml, not a bare shared object: the
// manifest is readable without mapping anything, which is what lets platform
// selection, dependencies and "why did this not load" be decided before any
// plugin code runs. See PLUGIN_DESIGN.md.
//
// Loading and initializing are two separate phases, and PhEngine runs them at
// two different moments:
//
//   load    before any subsystem initializes. Only dlopen + createPlugin(),
//           which is enough for the module's PH_REGISTRATION to run, so plugin
//           types and settings sections exist while the servers start up.
//   init    after every subsystem is initialized, so a plugin registering into
//           one (a physics provider, a script language) always finds it ready.
//
// Teardown mirrors it: every plugin finalizes before the first subsystem does,
// and the libraries stay mapped until the very end -- plugin-owned objects must
// not outlive the code that defines them. Both phases walk the plugins in load
// order (finalize in reverse), which is where dependency ordering will plug in.
class PH_API PhPluginServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPluginServer();
  ~PhPluginServer() override;

  // Delete copy/move to avoid DLL boundary issues
  PhPluginServer(const PhPluginServer &) = delete;
  PhPluginServer &operator=(const PhPluginServer &) = delete;
  PhPluginServer(PhPluginServer &&) = delete;
  PhPluginServer &operator=(PhPluginServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  // Phase A. Loads every bundle directly under `rootPath`, in id order. Called
  // once per search root (shipped, user-installed, project-vendored).
  void loadPluginsFromDirectory(const std::string &rootPath);

  // Phase A, one bundle: reads its manifest, maps the preloads named for this
  // platform, then the plugin's own module. Does not initialize it.
  std::shared_ptr<PhPlugin> loadBundle(const std::string &bundleDir);

  // Finalizes the plugin (if it was initialized) and unmaps its libraries.
  void unloadPlugin(const std::string &id);

  // Phase B. Initializes every loaded-but-uninitialized plugin, in load order.
  // A plugin whose initialize() fails is left loaded but inert: its types are
  // already in the registry and unmapping the library would dangle them.
  void initializePlugins();

  // Finalizes every initialized plugin in reverse load order. Called before any
  // subsystem finalizes; safe to call more than once.
  void finalizePlugins();

  size_t loadedPluginCount() const;
  bool isLoaded(const std::string &id) const;

  // Manifests of the loaded plugins, in load order. The read side every other
  // consumer (settings page, licenses, [extensions.*]) goes through.
  const std::vector<PhPluginManifest> &manifests() const;
  const PhPluginManifest *manifestOf(const std::string &id) const;

  // Absolute path of a loaded plugin's bundle directory, or empty.
  std::string bundleDir(const std::string &id) const;
};
