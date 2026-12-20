#include <reflection/PhReflection.hpp>
#include "PhTestPlugin.hpp"

// A plugin built against a different engine. It writes its exports by hand
// rather than through PH_REGISTER_PLUGIN so the epoch can be wrong on purpose:
// this is what a stale plugin looks like, and PhPluginServer has to refuse it
// before touching anything else in the module.
class PhTestPluginC : public PhPlugin {
public:
  bool initialize() override {
    PhTestPlugin::record("C:init");
    return true;
  }

  void finalize() override { PhTestPlugin::record("C:fini"); }
};

PH_PLUGIN_EXPORT const PhPluginAbi *phantomPluginAbi() {
  static const PhPluginAbi abi{PH_PLUGIN_ABI_EPOCH + 1000, "0.0.0",
                               PH_BUILD_CONFIG_TAG, PH_COMPILER_TAG};
  return &abi;
}

// Nothing of a refused module may run, what it registers included.
struct PhTestRefusedThing {};
PH_REGISTRATION {
  PhTestPlugin::record("C:register");
  PhType<PhTestRefusedThing>("TestRefusedThing").module("TestRefused");
}

PH_PLUGIN_EXPORT PhPlugin *createPlugin() { return new PhTestPluginC(); }

PH_PLUGIN_EXPORT void destroyPlugin(PhPlugin *plugin) { delete plugin; }
