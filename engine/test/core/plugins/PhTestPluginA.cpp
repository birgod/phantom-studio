#include <PhEngine.hpp>
#include <core/PhSubsystem.hpp>
#include "PhTestPlugin.hpp"
#include "PhTestPluginTypes.hpp"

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
    PhTestPluginResident<int>::used = true;
    if (std::getenv("PH_TEST_PLUGIN_SUBSYSTEM"))
      PhEngine::instance().registerSubsystem(
          std::make_unique<PhTestPluginASubsystem>());
    return true;
  }

  void finalize() override { PhTestPlugin::record("A:fini"); }
};

PH_REGISTER_PLUGIN(PhTestPluginA)

namespace {
int doubled(int value) { return value * 2; }
} // namespace

PH_REGISTRATION {
  PhEnum<PhTestPluginKind>("TestPluginKind")
      .module("TestPlugin.Parts")
      .value("Small", PhTestPluginKind::Small)
      .value("Large", PhTestPluginKind::Large);

  PhType<PhTestPluginThing>("TestPluginThing")
      .module("TestPlugin.Parts")
      .constructor<>()
      .property("size", &PhTestPluginThing::size)
      .property("kind", &PhTestPluginThing::kind);

  PhType<PhTestPluginSettings>("TestPluginSettings")
      .module("TestPlugin")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .property("quality", &PhTestPluginSettings::quality);

  PhType<PhTestPluginComponent3d>("TestPluginComponent3d")
      .module("TestPlugin")
      .base<PhComponent3d>()
      .constructor<>();

  PhType<PhTestPluginResource>("TestPluginResource")
      .module("TestPlugin")
      .base<PhResource>()
      .constructor<>();

  PhModule("TestPlugin")
      .constant("ANSWER", 42)
      .function("doubled", &doubled)
      .params({"value"});

  // Added to a module of the engine's.
  PhModule("Math").function("testPluginDoubled", &doubled).params({"value"});
}
