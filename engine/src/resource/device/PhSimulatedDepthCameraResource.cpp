#include "resource/device/PhSimulatedDepthCameraResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "reflection/PhReflection.hpp"

PhSimulatedDepthCameraResource::PhSimulatedDepthCameraResource()
    : _color(std::make_shared<PhCameraSensor>("Color", 4)),
      _depth(std::make_shared<PhDepthSensor>("Depth", 4)) {
  setSensors({_color, _depth});
}

PhSimulatedDepthCameraResource::~PhSimulatedDepthCameraResource() = default;

void PhSimulatedDepthCameraResource::onEnable() { setStreaming(true); }

void PhSimulatedDepthCameraResource::onDisable() { setStreaming(false); }

PH_REGISTRATION {
  PhType<PhSimulatedDepthCameraResource>("SimulatedDepthCameraResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta(PhMeta::Description,
                 "A depth camera a 3D scene films (Simulated Camera component "
                 "on a camera node): colour and depth read like a RealSense's, "
                 "so SLAM runs in simulation as on the robot.");
}
