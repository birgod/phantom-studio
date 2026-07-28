#include "PhTestPlugin.hpp"

// A plugin whose initialize() fails. Its finalize() must never run, and
// tearing the server down must not call back into it after the library is
// unmapped.
class PhTestPluginB : public PhPlugin {
public:
  bool initialize() override {
    PhTestPlugin::record("B:init");
    return false;
  }

  void finalize() override { PhTestPlugin::record("B:fini"); }
};

PH_REGISTER_PLUGIN(PhTestPluginB)
