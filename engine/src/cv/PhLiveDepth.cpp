#include "cv/PhLiveDepth.hpp"

#include "core/PhPointCloud.hpp"
#include "cv/PhObjects3d.hpp"
#include "cv/PhOccupancyGrid.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

PhLevelledDepth phLevelledDepth(const PhDepthFrame &depth,
                                const PhVector3f &cameraPosition,
                                const PhQuaternionf &cameraRotation,
                                float mapFloorY, int stride, float maxDepth,
                                float floorSearch) {
  PhLevelledDepth out;
  out.floorY = out.floor = mapFloorY;
  PhDepthOps::PointCloudParams params;
  params.stride = std::max(stride, 1);
  params.maxDepth = maxDepth;
  params.axes = PhSensorAxes::Scene;
  const PhPointCloud cloud = PhDepthOps::depthToPointCloud(depth, params);
  out.points.reserve(cloud.getPointCount());
  out.inCamera.reserve(cloud.getPointCount());
  const PhQuaternionf turn = cameraRotation.normalized();
  PhVector3f p;
  for (uint32_t k = 0; k < cloud.getPointCount(); ++k)
    if (cloud.readPosition(k, p)) {
      out.points.push_back(cameraPosition + turn * p);
      out.inCamera.push_back(p);
    }

  if (const auto plane = phFloorPlane(out.points)) {
    const PhVector3f &n = plane->normal;
    const float under = (plane->distance - n.x() * cameraPosition.x() -
                         n.z() * cameraPosition.z()) /
                        n.y();
    if (std::abs(under - mapFloorY) <= floorSearch) {
      out.floorSeen = true;
      out.floor = under;
      out.tilt = std::acos(std::clamp(n.y(), -1.0f, 1.0f)) * 180.0f /
                 std::numbers::pi_v<float>;
      for (PhVector3f &q : out.points)
        q.y() = mapFloorY + n.dot(q) - plane->distance;
      return out;
    }
  }
  if (const auto floor = phFloorFromPoints(out.points, mapFloorY)) {
    out.floorSeen = true;
    out.floor = out.floorY = *floor;
  }
  return out;
}
