#include "resource/device/PhSimulatedImuResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

PhSimulatedImuResource::PhSimulatedImuResource()
    : _imu(std::make_shared<PhImuSensor>("Imu", 8)) {
  setSensors({_imu});
}

PhSimulatedImuResource::~PhSimulatedImuResource() = default;

void PhSimulatedImuResource::onEnable() { setStreaming(true); }

void PhSimulatedImuResource::onDisable() { setStreaming(false); }

PH_REGISTRATION {
  PhType<PhSimulatedImuResource>("SimulatedImuResource")
      .module("Resource")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "rotate-clockwise")
      .typeMeta(PhMeta::AssetColor, "#3ec7a6")
      .typeMeta(PhMeta::Description,
                "An IMU a 3D scene measures (Simulated IMU component on a "
                "robot's link): read like a real IMU, so a simulation and the "
                "robot differ only in which IMU asset is chosen.");
}
