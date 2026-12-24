#include "PhOnlineAssetsPlugin.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetSourceServer.hpp>
#include "PhPolyHaven.hpp"

#include <memory>

bool PhOnlineAssetsPlugin::initialize() {
  if (_initialized)
    return false;
  if (auto *sources = PhEngine::instance().findSubsystem<PhAssetSourceServer>())
    sources->addSource(std::make_shared<PhPolyHaven>());
  _initialized = true;
  return true;
}

void PhOnlineAssetsPlugin::finalize() {
  if (!_initialized)
    return;
  // Returns once nothing of this module runs any more.
  if (auto *sources = PhEngine::instance().findSubsystem<PhAssetSourceServer>())
    sources->removeSource(PhPolyHaven::kName);
  _initialized = false;
}
