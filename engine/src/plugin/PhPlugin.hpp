#pragma once

#include "plugin/PhPluginAbi.hpp"
#include "reflection/PhApi.hpp"

// A plugin's two phases. PhPluginServer maps the library first (which is what
// runs the module's PH_REGISTRATION) and only calls initialize() once every
// subsystem is up, so registering into one here is always well defined.
// finalize() runs before the first subsystem goes down.
//
// A plugin may bring subsystems of its own: registered from initialize()
// (PhEngine::registerSubsystem), each comes up there and then, and is finalized
// and destroyed before the plugin's finalize() without the plugin saying so.
class PhPlugin {
public:
  PhPlugin() = default;
  virtual ~PhPlugin() = default;

  virtual bool initialize() = 0;
  virtual void finalize() = 0;
};

// The three symbols a plugin module exports. phantomPluginAbi() is read before
// anything else in the module is touched -- see PhPluginAbi.hpp.
#define PH_REGISTER_PLUGIN(ClassName)                                          \
  PH_PLUGIN_EXPORT const PhPluginAbi *phantomPluginAbi() {                     \
    static const PhPluginAbi abi{PH_PLUGIN_ABI_EPOCH, PH_APP_VERSION,          \
                                 PH_BUILD_CONFIG_TAG, PH_COMPILER_TAG};        \
    return &abi;                                                               \
  }                                                                            \
  PH_PLUGIN_EXPORT PhPlugin *createPlugin() { return new ClassName(); }        \
  PH_PLUGIN_EXPORT void destroyPlugin(PhPlugin *plugin) { delete plugin; }
