#include "resource/device/PhSimulatedCameraResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

PhSimulatedCameraResource::PhSimulatedCameraResource()
    : _color(std::make_shared<PhCameraSensor>("Color", 4)) {
  setSensors({_color});
}

PhSimulatedCameraResource::~PhSimulatedCameraResource() = default;

void PhSimulatedCameraResource::onEnable() { setStreaming(true); }

void PhSimulatedCameraResource::onDisable() { setStreaming(false); }

PH_REGISTRATION {
  PhType<PhSimulatedCameraResource>("SimulatedCameraResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta(PhMeta::Description,
                 "A camera a 3D scene films (Simulated Camera component on a "
                 "camera node): read like a real camera, so a simulation and "
                 "the robot differ only in which camera asset is chosen.");
}
