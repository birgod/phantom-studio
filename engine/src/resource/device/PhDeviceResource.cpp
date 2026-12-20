#include "resource/device/PhDeviceResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  // No constructor: what can be created is a concrete type.
  PhType<PhDeviceResource>("DeviceResource")
      .module("Resource")
      .base<PhSensorSourceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "target")
      .typeMeta(PhMeta::AssetColor, "#3ec7a6");
}
