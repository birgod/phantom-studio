#include "resource/device/PhOdometryResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

// A second of poses at 64 Hz, for a reader that wants the one at a camera
// frame's time (phPoseAt).
PhOdometryResource::PhOdometryResource()
    : _pose(std::make_shared<PhPoseSensor>("Odometry", 64)) {
  setSensors({_pose});
}

PhOdometryResource::~PhOdometryResource() = default;

void PhOdometryResource::onEnable() { setStreaming(true); }

void PhOdometryResource::onDisable() { setStreaming(false); }

PH_REGISTRATION {
  PhType<PhOdometryResource>("OdometryResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "route")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .type_meta(PhMeta::Description,
                 "Where a robot's own motion puts its base, worked out by a "
                 "scene (Leg Odometry component): a Pose sensor for SLAM's "
                 "odometry or a ROS Publisher.");
}
