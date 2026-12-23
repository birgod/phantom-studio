#include "scene/3d/PhShownPoints3d.hpp"

#include "resource/3d/PhPointCloudResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhPointCloudRendererComponent3d.hpp"
#include "scene/3d/components/PhSensorComponent3d.hpp"

PhShownPoints3d PhShownPoints3d::of(const PhNode3d &node) {
  PhShownPoints3d shown;
  shown.toWorld = node.worldMatrix();
  if (const auto *drawn =
          node.getComponent<PhPointCloudRendererComponent3d>()) {
    shown.cloud = drawn->pointCloud().shared();
  } else if (const auto *sensor = node.getComponent<PhSensorComponent3d>()) {
    const auto measured = sensor->shownPoints();
    shown.cloud = measured.cloud;
    shown.toWorld = shown.toWorld * measured.toNode;
  }
  return shown;
}
