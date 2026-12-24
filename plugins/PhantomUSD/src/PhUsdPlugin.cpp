#include "PhUsdPlugin.hpp"

#include "core/PhLog.hpp"
#include "PhUsdLibrary.hpp"

bool PhUsdPlugin::initialize() {
  phUsdPinModule();
  if (!phUsdHasSchemas()) {
    PH_LOG_ERROR("PhUsdPlugin: OpenUSD's schemas are not in the folder 'usd' "
                 "beside its library, and no stage can be read without them");
    return false;
  }
  return true;
}

void PhUsdPlugin::finalize() {}

PH_REGISTER_PLUGIN(PhUsdPlugin)
