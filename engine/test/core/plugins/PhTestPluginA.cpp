#include <PhEngine.hpp>
#include <core/PhSubsystem.hpp>
#include "PhTestPlugin.hpp"

#include <memory>

namespace {

// A subsystem of the plugin's own, brought only when PH_TEST_PLUGIN_SUBSYSTEM
// is set so the other tests see the plain plugin.
class PhTestPluginASubsystem : public PhSubsystem {
public:
  ~PhTestPluginASubsystem() override {
    PhTestPlugin::record("A.subsystem:destroy");
  }
  bool initialize() override {
    PhTestPlugin::record("A.subsystem:init");
    return true;
  }
  void finalize() override { PhTestPlugin::record("A.subsystem:fini"); }
};

} // namespace

// A plugin that initializes cleanly.
class PhTestPluginA : public PhPlugin {
public:
  bool initialize() override {
    PhTestPlugin::record("A:init");
    if (std::getenv("PH_TEST_PLUGIN_SUBSYSTEM"))
      PhEngine::getInstance().registerSubsystem(
          std::make_unique<PhTestPluginASubsystem>());
    return true;
  }

  void finalize() override { PhTestPlugin::record("A:fini"); }
};

PH_REGISTER_PLUGIN(PhTestPluginA)
