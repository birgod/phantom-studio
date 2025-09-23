#pragma once

#include "PhApi.hpp"

class PH_API PhPluginInterface {
public:
  PhPluginInterface() = default;
  virtual ~PhPluginInterface() = default;

  virtual bool initialize() = 0;
  virtual void finalize() = 0;
};

#define PH_REGISTER_PLUGIN_CLASS(ClassName)                                    \
  PH_PLUGIN_EXPORT PhPluginInterface *createPlugin() {                         \
    return new ClassName();                                                    \
  }                                                                            \
  PH_PLUGIN_EXPORT void destroyPlugin(PhPluginInterface *plugin) {             \
    delete plugin;                                                             \
  }
