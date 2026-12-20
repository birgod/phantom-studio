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
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "camera")
      .typeMeta(PhMeta::AssetColor, "#3ec7a6")
      .typeMeta(PhMeta::AssetPreview, "media")
      .typeMeta(PhMeta::Description,
                "A camera a 3D scene films (Simulated Camera component on a "
                "camera node): read like a real camera, so a simulation and "
                "the robot differ only in which camera asset is chosen.");
}
