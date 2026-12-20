#include "resource/device/PhProcessorResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  // No constructor: what can be created is a concrete type.
  PhType<PhProcessorResource>("ProcessorResource")
      .module("Resource")
      .base<PhSensorSourceResource>()
      .typeMeta(PhMeta::Category, "Processing")
      .typeMeta(PhMeta::AssetIcon, "adjustments")
      .typeMeta(PhMeta::AssetColor, "#6aa6ff");
}
