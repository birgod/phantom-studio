#include "resource/device/PhDeviceResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  // No constructor: what can be created is a concrete type.
  PhType<PhDeviceResource>("DeviceResource")
      .module("Resource")
      .base_class<PhSensorSourceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta(PhMeta::AssetColor, "#3ec7a6");
}
