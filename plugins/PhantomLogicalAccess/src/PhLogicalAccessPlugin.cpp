#include "PhLogicalAccessPlugin.hpp"
#include "PhLogicalAccessProvider.hpp"
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhPluginManifest.hpp>
#include <PhPluginServer.hpp>
#include <PhReflection.hpp>
#include <PhRfidServer.hpp>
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
  const PhPluginInfo *self =
      plugins ? plugins->pluginInfo("LogicalAccess") : nullptr;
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

bool PhLogicalAccessPlugin::initialize() {
  if (_initialized)
    return false;
  pointLibraryManagerAtTheBundle();

  if (auto *server = PhEngine::getInstance().getSubsystem<PhRfidServer>())
    server->registerProvider(std::make_shared<PhLogicalAccessProvider>());
  _initialized = true;
  return true;
}

void PhLogicalAccessPlugin::finalize() {
  if (!_initialized)
    return;
  // Closes every reader this backend opened, and joins their threads, before
  // this module is unmapped -- the handles and the threads are code that is
  // about to go away.
  if (auto *server = PhEngine::getInstance().getSubsystem<PhRfidServer>())
    server->unregisterProvider(PhLogicalAccessProvider::kName);
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhLogicalAccessPlugin>("LogicalAccessPlugin")
      .module("LogicalAccess")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhLogicalAccessPlugin::initialize)
      .method("finalize", &PhLogicalAccessPlugin::finalize);
}
