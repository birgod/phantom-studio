#include "PhRosEncode.hpp"

#include "core/PhPointCloud.hpp"
#include "device/sensor/PhSensor.hpp"
#include "scene/graph/nodes/network/PhEncodePointCloudNode.hpp"

#include <algorithm>
#include <span>

namespace PhRosEncode {

namespace {

void writePose(PhCdrWriter &cdr, const PhVector3f &position,
               const PhQuaternionf &rotation) {
  for (int i = 0; i < 3; ++i)
    cdr.write(static_cast<double>(position[i]));
  cdr.write(static_cast<double>(rotation.x()));
  cdr.write(static_cast<double>(rotation.y()));
  cdr.write(static_cast<double>(rotation.z()));
  cdr.write(static_cast<double>(rotation.w()));
}

struct Placed {
  PhVector3f position;
  PhQuaternionf rotation;
};

Placed placed(const PhPoseFrame &pose, bool sceneAxes) {
  if (!sceneAxes)
    return {pose.position, pose.rotation.normalized()};
  return {pointFromScene(pose.position),
          rotationFromScene(pose.rotation.normalized())};
}

} // namespace

PhVector3f pointFromScene(const PhVector3f &scene) {
  return {scene.z(), -scene.x(), scene.y()};
}

PhQuaternionf rotationFromScene(const PhQuaternionf &scene) {
  // An axis is axial: the mirror between the two negates it as it moves it.
  const PhVector3f axis = -pointFromScene({scene.x(), scene.y(), scene.z()});
  return {scene.w(), axis.x(), axis.y(), axis.z()};
}

std::vector<std::byte> occupancyGrid(const PhOccupancyGridFrame &grid,
                                     const PhRosHeader &header) {
  PhCdrWriter cdr;
  phWriteRosHeader(cdr, header);
  // MapMetaData: when the map was made, then its cells.
  const int64_t loaded = std::max<int64_t>(header.timeNs, 0);
  cdr.write(static_cast<int32_t>(loaded / 1'000'000'000));
  cdr.write(static_cast<uint32_t>(loaded % 1'000'000'000));
  cdr.write(grid.cellSize);
  const int width = grid.height; // along ROS x: the scene's z
  const int height = grid.width; // along ROS y: the scene's -x
  cdr.write(static_cast<uint32_t>(width));
  cdr.write(static_cast<uint32_t>(height));
  // Cell (0, 0)'s corner: the scene's far -x is ROS's near y.
  const PhVector3f origin(
      grid.originZ, -(grid.originX + grid.width * grid.cellSize), grid.floorY);
  writePose(cdr, origin, PhQuaternionf::Identity());
  std::vector<int8_t> cells(static_cast<size_t>(width) * height);
  for (int v = 0; v < height; ++v)
    for (int u = 0; u < width; ++u)
      cells[static_cast<size_t>(v) * width + u] =
          grid.at(grid.width - 1 - v, u);
  cdr.writeSequence(std::span<const int8_t>(cells));
  return cdr.take();
}

std::vector<std::byte> poseStamped(const PhPoseFrame &pose,
                                   const PhRosHeader &header, bool sceneAxes) {
  PhCdrWriter cdr;
  phWriteRosHeader(cdr, header);
  const Placed at = placed(pose, sceneAxes);
  writePose(cdr, at.position, at.rotation);
  return cdr.take();
}

std::vector<std::byte> transform(const PhPoseFrame &pose,
                                 const PhRosHeader &header,
                                 const std::string &child, bool sceneAxes) {
  PhCdrWriter cdr;
  cdr.write(static_cast<uint32_t>(1)); // transforms
  phWriteRosHeader(cdr, header);
  cdr.writeString(child);
  // geometry_msgs/Transform has the layout of a Pose: a vector, a rotation.
  const Placed at = placed(pose, sceneAxes);
  writePose(cdr, at.position, at.rotation);
  return cdr.take();
}

std::vector<std::byte> pointCloud(const PhPointCloud &cloud,
                                  const PhRosHeader &header, bool sceneAxes) {
  PhMatrix4f axes = PhMatrix4f::Identity();
  if (sceneAxes) {
    axes = PhMatrix4f::Zero();
    axes(0, 2) = 1.0f;  // ROS x: the scene's z
    axes(1, 0) = -1.0f; // ROS y: the scene's -x
    axes(2, 1) = 1.0f;  // ROS z: the scene's y
    axes(3, 3) = 1.0f;
  }
  return phEncodePointCloud2(cloud, header, cloud.hasAttribute("color"),
                             cloud.hasAttribute("intensity"), axes);
}

} // namespace PhRosEncode
