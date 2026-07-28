#pragma once

#include "PhApi.hpp"

// A plugin's two phases. PhPluginServer maps the library first (which is what
// runs the module's PH_REGISTRATION) and only calls initialize() once every
// subsystem is up, so registering into one here is always well defined.
// finalize() runs before the first subsystem goes down.
class PhPlugin {
public:
  PhPlugin() = default;
  virtual ~PhPlugin() = default;

  virtual bool initialize() = 0;
  virtual void finalize() = 0;
};

#define PH_REGISTER_PLUGIN(ClassName)                                          \
  PH_PLUGIN_EXPORT PhPlugin *createPlugin() { return new ClassName(); }        \
  PH_PLUGIN_EXPORT void destroyPlugin(PhPlugin *plugin) { delete plugin; }
