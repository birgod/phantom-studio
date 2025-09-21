#pragma once

#include "PhClass.hpp"

class PH_API PhPlugin : public PhClass {
  PH_CLASS(PhPlugin, PhClass)

public:
  PhPlugin() = default;
  virtual ~PhPlugin() = default;

  PH_PURE_VIRTUAL_METHOD(bool, initialize);
  PH_PURE_VIRTUAL_METHOD(void, finalize);
};

PH_REGISTER_ABSTRACT_CLASS(PhPlugin)

#define PH_REGISTER_PLUGIN(ClassName)                                          \
  PH_PLUGIN_EXPORT PhPlugin *createPlugin() { return new ClassName(); }        \
  PH_PLUGIN_EXPORT void destroyPlugin(PhPlugin *plugin) { delete plugin; }
