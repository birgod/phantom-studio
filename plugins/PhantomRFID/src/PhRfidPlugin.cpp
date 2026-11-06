#include "PhRfidPlugin.hpp"
#include "PhLogicalAccessReaderResource.hpp"
#include "PhRfidChipDevices.hpp"
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhPluginManifest.hpp>
#include <PhPluginServer.hpp>
#include <PhReflection.hpp>
#include <logicalaccess/plugins/llacommon/settings.hpp>

namespace {

// ⚠️ LLA loads its reader and card backends with dlopen at runtime, from the
// folders in its own Settings -- so they are not link dependencies and the
// bundler's GET_RUNTIME_DEPENDENCIES never sees them. The CMakeLists copies
// them into the bundle explicitly; this points LLA at that directory.
//
// Without it nothing fails: on Linux LLA's default folder is the *current
// working directory* (Settings::getDllPath() returns it), so
// getReaderProvider("PCSC") quietly returns null and the only symptom is a
// machine with a reader attached reporting that it has none.
void pointLibraryManagerAtTheBundle() {
  auto *plugins = PhEngine::getInstance().getSubsystem<PhPluginServer>();
  const PhPluginInfo *self = plugins ? plugins->pluginInfo("RFID") : nullptr;
  if (!self || self->bundleDir.empty()) {
    PH_LOG_WARN("logicalaccess: cannot locate this plugin's bundle; reader "
                "backends will not be found");
    return;
  }
  const std::string backends =
      self->bundleDir + "/bin/" + PhPluginManifest::platformTag();
  auto *settings = logicalaccess::Settings::getInstance();
  settings->PluginFolders.insert(settings->PluginFolders.begin(), backends);
  PH_LOG_INFO("logicalaccess: reader backends in {}", backends);
}

} // namespace

bool PhRfidPlugin::initialize() {
  if (_initialized)
    return false;
  pointLibraryManagerAtTheBundle();
  // Nothing to register by hand: the reader devices are reflected types, so
  // the asset browser offers them and every RFID node takes them as soon as
  // this module is loaded.
  _initialized = true;
  return true;
}

void PhRfidPlugin::finalize() {
  if (!_initialized)
    return;
  // The reader threads run this module's code -- the handles, the finders --
  // and it is unmapped right after this returns.
  PhRfidReaderResource::stopAll([](PhRfidReaderResource &reader) {
    return dynamic_cast<PhRfidChipReaderBase *>(&reader) != nullptr ||
           dynamic_cast<PhLogicalAccessReaderResource *>(&reader) != nullptr;
  });
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhRfidPlugin>("RfidPlugin")
      .module("RFID")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhRfidPlugin::initialize)
      .method("finalize", &PhRfidPlugin::finalize);
}
