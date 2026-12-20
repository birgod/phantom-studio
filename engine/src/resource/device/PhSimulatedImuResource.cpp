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
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "rotate-clockwise")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .type_meta(PhMeta::Description,
                 "An IMU a 3D scene measures (Simulated IMU component on a "
                 "robot's link): read like a real IMU, so a simulation and the "
                 "robot differ only in which IMU asset is chosen.");
}
