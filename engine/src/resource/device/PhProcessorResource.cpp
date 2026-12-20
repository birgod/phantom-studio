#include "resource/device/PhProcessorResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  // No constructor: what can be created is a concrete type.
  PhType<PhProcessorResource>("ProcessorResource")
      .module("Resource")
      .base_class<PhSensorSourceResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "adjustments")
      .type_meta(PhMeta::AssetColor, "#6aa6ff");
}
