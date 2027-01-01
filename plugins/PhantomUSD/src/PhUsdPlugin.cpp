#include "PhUsdPlugin.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhLog.hpp"
#include "PhUsdAssetImporter.hpp"
#include "PhUsdLibrary.hpp"

#include <memory>

bool PhUsdPlugin::initialize() {
  phUsdPinModule();
  phUsdKeepFilesFree();
  phUsdStartLogging();
  if (!phUsdHasSchemas()) {
    PH_LOG_ERROR("PhUsdPlugin: OpenUSD's schemas are not in the folder 'usd' "
                 "beside its library, and no stage can be read without them");
    phUsdStopLogging();
    return false;
  }
  if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>())
    assets->registerImporter(std::make_shared<PhUsdAssetImporter>());
  return true;
}

void PhUsdPlugin::finalize() {
  if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>())
    assets->unregisterImporter(PhUsdAssetImporter().name());
  phUsdStopLogging();
}

PH_REGISTER_PLUGIN(PhUsdPlugin)
