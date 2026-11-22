#include "PhRosEncode.hpp"

#include "core/PhPointCloud.hpp"
#include "device/sensor/PhSensor.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "scene/graph/nodes/network/PhEncodePointCloudNode.hpp"

#include <algorithm>
#include <array>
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

// An object's box in ROS's axes: its middle, its turn about z, and how big it
// is along its own x (the scene's depth, z), y (width, x) and z (height).
struct Box {
  PhVector3f centre;
  PhQuaternionf rotation;
  PhVector3f size;
};

Box boxOf(const PhTrackedObject &object) {
  const PhVector3f middle(object.position.x(),
                          object.position.y() + 0.5f * object.height,
                          object.position.z());
  const PhQuaternionf turn(PhVector3f(0.0f, 1.0f, 0.0f), object.yaw);
  return {pointFromScene(middle), rotationFromScene(turn),
          PhVector3f(object.depth, object.width, object.height)};
}

void writeEmptySequence(PhCdrWriter &cdr) { cdr.write(uint32_t{0}); }

void writeColour(PhCdrWriter &cdr, const PhColor &colour, float alpha) {
  cdr.write(colour.r);
  cdr.write(colour.g);
  cdr.write(colour.b);
  cdr.write(alpha);
}

// visualization_msgs/msg/Marker, its fields in order.
struct Marker {
  std::string ns;
  int32_t id = 0;
  int32_t type = 0;
  int32_t action = 0;
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  PhQuaternionf rotation = PhQuaternionf::Identity();
  PhVector3f scale = PhVector3f(1.0f, 1.0f, 1.0f);
  PhColor colour = PhColor::White;
  float alpha = 1.0f;
  std::string text;
};

constexpr int32_t kCube = 1;
constexpr int32_t kText = 9;
constexpr int32_t kAdd = 0;
constexpr int32_t kDeleteAll = 3;

void writeMarker(PhCdrWriter &cdr, const PhRosHeader &header,
                 const Marker &marker) {
  phWriteRosHeader(cdr, header);
  cdr.writeString(marker.ns);
  cdr.write(marker.id);
  cdr.write(marker.type);
  cdr.write(marker.action);
  writePose(cdr, marker.position, marker.rotation);
  for (int i = 0; i < 3; ++i)
    cdr.write(static_cast<double>(marker.scale[i]));
  writeColour(cdr, marker.colour, marker.alpha);
  cdr.write(int32_t{0});     // lifetime: for ever
  cdr.write(uint32_t{0});    // (nanoseconds)
  cdr.write(uint8_t{0});     // frame_locked
  writeEmptySequence(cdr);   // points
  writeEmptySequence(cdr);   // colors
  cdr.writeString("");       // texture_resource
  phWriteRosHeader(cdr, {}); // texture: a CompressedImage, empty
  cdr.writeString("");
  writeEmptySequence(cdr);
  writeEmptySequence(cdr); // uv_coordinates
  cdr.writeString(marker.text);
  cdr.writeString(""); // mesh_resource
  cdr.writeString(""); // mesh_file: a MeshFile, empty
  writeEmptySequence(cdr);
  cdr.write(uint8_t{0}); // mesh_use_embedded_materials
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

std::vector<std::byte> detections(const PhObjectFrame &objects,
                                  const PhRosHeader &header) {
  PhCdrWriter cdr;
  phWriteRosHeader(cdr, header);
  cdr.write(static_cast<uint32_t>(objects.objects.size()));
  for (const PhTrackedObject &object : objects.objects) {
    const Box box = boxOf(object);
    phWriteRosHeader(cdr, header);
    // results: one hypothesis, where the box is.
    cdr.write(uint32_t{1});
    cdr.writeString(object.label);
    cdr.write(static_cast<double>(object.score));
    writePose(cdr, box.centre, box.rotation);
    for (int i = 0; i < 36; ++i) // covariance: not known
      cdr.write(0.0);
    // bbox
    writePose(cdr, box.centre, box.rotation);
    for (int i = 0; i < 3; ++i)
      cdr.write(static_cast<double>(box.size[i]));
    cdr.writeString(std::to_string(object.id));
  }
  return cdr.take();
}

std::vector<std::byte> markers(const PhObjectFrame &objects,
                               const PhRosHeader &header) {
  PhCdrWriter cdr;
  cdr.write(static_cast<uint32_t>(1 + 2 * objects.objects.size()));
  // Those gone since the last message go with the rest.
  Marker clear;
  clear.action = kDeleteAll;
  writeMarker(cdr, header, clear);
  for (const PhTrackedObject &object : objects.objects) {
    const Box box = boxOf(object);
    Marker cube;
    cube.ns = "objects";
    cube.id = object.id;
    cube.type = kCube;
    cube.action = kAdd;
    cube.position = box.centre;
    cube.rotation = box.rotation;
    cube.scale =
        PhVector3f(std::max(box.size.x(), 0.01f), std::max(box.size.y(), 0.01f),
                   std::max(box.size.z(), 0.01f));
    cube.colour = phObjectLabelColour(object.label);
    cube.alpha = 0.5f;
    writeMarker(cdr, header, cube);
    Marker label = cube;
    label.ns = "labels";
    label.type = kText;
    label.rotation = PhQuaternionf::Identity();
    label.position.z() += 0.5f * box.size.z() + 0.15f;
    label.scale = PhVector3f(0.0f, 0.0f, 0.15f); // text height, metres
    label.alpha = 1.0f;
    label.text = (object.label.empty() ? std::string("object") : object.label) +
                 " " + std::to_string(object.id);
    writeMarker(cdr, header, label);
  }
  return cdr.take();
}

} // namespace PhRosEncode
