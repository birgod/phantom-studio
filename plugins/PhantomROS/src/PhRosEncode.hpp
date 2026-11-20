#pragma once

#include "cv/PhOccupancyGrid.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"

#include <cstddef>
#include <string>
#include <vector>

class PhPointCloud;
struct PhPoseFrame;

// Samples as ROS 2 messages, serialized (CDR) the way rmw writes them, for a
// publisher that sends bytes: no message header of ROS's is needed to make
// them, so they are made (and tested) where ROS is not installed.
//
// What is said in a scene's axes (x right, y up, z forward, left handed) is
// turned to ROS's (x forward, y left, z up, REP 103) -- the inverse of
// PhRosAxes: scene z is ROS x, scene -x ROS y, scene y ROS z.
namespace PhRosEncode {

PhVector3f pointFromScene(const PhVector3f &scene);
// The same turn, about the mirrored axis.
PhQuaternionf rotationFromScene(const PhQuaternionf &scene);

// nav_msgs/msg/OccupancyGrid. The grid lies on ROS's x-y plane at the floor's
// height: its width runs along ROS x (the scene's z), its height along ROS y
// (the scene's -x), cell (0, 0) at `origin`.
std::vector<std::byte> occupancyGrid(const PhOccupancyGridFrame &grid,
                                     const PhRosHeader &header);

// geometry_msgs/msg/PoseStamped. `sceneAxes` turns a pose said in the
// scene's axes into ROS's: the frame it places comes out x forward, y left,
// z up (a base_link or camera_link), as the parent does.
std::vector<std::byte> poseStamped(const PhPoseFrame &pose,
                                   const PhRosHeader &header, bool sceneAxes);

// tf2_msgs/msg/TFMessage with one transform: `child` at `pose` in the
// header's frame.
std::vector<std::byte> transform(const PhPoseFrame &pose,
                                 const PhRosHeader &header,
                                 const std::string &child, bool sceneAxes);

// sensor_msgs/msg/PointCloud2, with colour when the cloud has it.
std::vector<std::byte> pointCloud(const PhPointCloud &cloud,
                                  const PhRosHeader &header, bool sceneAxes);

} // namespace PhRosEncode
