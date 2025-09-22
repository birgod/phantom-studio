#pragma once

#include "PhClass.hpp"

class PH_API PhPluginInterface : public PhClass {
  PH_CLASS(PhPluginInterface, PhClass)

public:
  PhPluginInterface() = default;
  virtual ~PhPluginInterface() = default;

  PH_PURE_VIRTUAL_METHOD(bool, initialize);
  PH_PURE_VIRTUAL_METHOD(void, finalize);
};

PH_REGISTER_ABSTRACT_CLASS(PhPluginInterface)

#define PH_REGISTER_PLUGIN_CLASS(ClassName)                                    \
  PH_REGISTER_CLASS(ClassName)                                                 \
  PH_PLUGIN_EXPORT PhPluginInterface *createPlugin() {                         \
    return new ClassName();                                                    \
  }                                                                            \
  PH_PLUGIN_EXPORT void destroyPlugin(PhPluginInterface *plugin) {             \
    delete plugin;                                                             \
  }
