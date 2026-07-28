#include "PhTestPlugin.hpp"

// A plugin that initializes cleanly.
class PhTestPluginA : public PhPlugin {
public:
  bool initialize() override {
    PhTestPlugin::record("A:init");
    return true;
  }

  void finalize() override { PhTestPlugin::record("A:fini"); }
};

PH_REGISTER_PLUGIN(PhTestPluginA)
