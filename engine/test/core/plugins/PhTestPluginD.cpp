#include "PhTestPlugin.hpp"

// A plugin that initializes cleanly and registers nothing: what another one can
// depend on.
class PhTestPluginD : public PhPlugin {
public:
  bool initialize() override {
    PhTestPlugin::record("D:init");
    return true;
  }

  void finalize() override { PhTestPlugin::record("D:fini"); }
};

PH_REGISTER_PLUGIN(PhTestPluginD)
