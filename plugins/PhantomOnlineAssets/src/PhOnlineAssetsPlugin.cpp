#include "PhOnlineAssetsPlugin.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetSourceServer.hpp>
#include "PhAmbientCg.hpp"
#include "PhBlendKit.hpp"
#include "PhPolyHaven.hpp"
#include "PhSketchfab.hpp"

#include <memory>

bool PhOnlineAssetsPlugin::initialize() {
  if (_initialized)
    return false;
  if (auto *sources =
          PhEngine::instance().findSubsystem<PhAssetSourceServer>()) {
    sources->addSource(std::make_shared<PhPolyHaven>());
    sources->addSource(std::make_shared<PhAmbientCg>());
    sources->addSource(std::make_shared<PhBlendKit>());
    sources->addSource(std::make_shared<PhSketchfab>());
  }
  _initialized = true;
  return true;
}

void PhOnlineAssetsPlugin::finalize() {
  if (!_initialized)
    return;
  // Returns once nothing of this module runs any more.
  if (auto *sources =
          PhEngine::instance().findSubsystem<PhAssetSourceServer>()) {
    sources->removeSource(PhSketchfab::kName);
    sources->removeSource(PhBlendKit::kName);
    sources->removeSource(PhAmbientCg::kName);
    sources->removeSource(PhPolyHaven::kName);
  }
  _initialized = false;
}
