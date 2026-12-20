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
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "camera")
      .typeMeta(PhMeta::AssetColor, "#3ec7a6")
      .typeMeta(PhMeta::AssetPreview, "media")
      .typeMeta(PhMeta::Description,
                "A depth camera a 3D scene films (Simulated Camera component "
                "on a camera node): colour and depth read like a RealSense's, "
                "so SLAM runs in simulation as on the robot.");
}
