#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "resource/PhResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <memory>
#include <string>

// How a ROS Publisher reads the positions in what it sends.
enum class PhRosPublishAxes {
  // A scene's axes (x right, y up, z forward): a SLAM map and its pose, a
  // tracker's. Turned to ROS's (x forward, y left, z up).
  Scene,
  // The sensor's own frame, sent as it is: a camera's optical frame is ROS's
  // optical frame too.
  Sensor,
};

// Sends an asset's sensors to ROS 2 as topics (New Asset > Device > ROS
// Publisher): a SLAM's map, pose and occupancy grid to a path planner (Nav2),
// RViz or a robot's other nodes, from Phantom Studio running on the robot.
//
// Each sensor of a kind ROS has a message for becomes a topic,
// "<namespace>/<sensor>" unless `topics` names another:
//   OccupancyGrid  nav_msgs/msg/OccupancyGrid, latched (a late subscriber
//                  gets the newest map)
//   PointCloud     sensor_msgs/msg/PointCloud2
//   Pose           geometry_msgs/msg/PoseStamped, and on /tf from `frameId`
//                  to `tfChildFrame` when that is set
// Messages are stamped in `frameId` at ROS's time (the system clock) of when
// the sample was taken.
//
// While publishing, the source runs (the publisher claims it) whether or not
// anything else uses it. `publishing` is kept with the asset, so a project
// opened on the robot publishes without anyone pressing anything.
class PhRosPublisherResource : public PhResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhRosPublisherResource();
  ~PhRosPublisherResource() override;

  PhRef<PhSensorSourceResource> getSource() const;
  void setSource(PhRef<PhSensorSourceResource> source);

  bool isPublishing() const;
  void setPublishing(bool publishing);
  void startPublishing();
  void stopPublishing();

  // Where topics go, "/phantom": a sensor "Occupancy" on "/phantom/occupancy".
  std::string getTopicNamespace() const;
  void setTopicNamespace(const std::string &topicNamespace);
  // A sensor's own topic, one per line: "Occupancy /map".
  std::string getTopics() const;
  void setTopics(const std::string &lines);
  std::string getFrameId() const;
  void setFrameId(const std::string &frameId);
  PhRosPublishAxes getAxes() const;
  void setAxes(PhRosPublishAxes axes);
  std::string getTfChildFrame() const;
  void setTfChildFrame(const std::string &frame);

  PhDiagnostic getStatus() const;

  // The topic a sensor goes to: its line in `topics`, else the namespace and
  // the sensor's name made a ROS name ("Depth Map" -> "depth_map").
  static std::string topicFor(const std::string &topicNamespace,
                              const std::string &topics,
                              const std::string &sensor);

  // Stops every publisher's thread: they run this module's code. Called by the
  // plugin before it stops ROS.
  static void stopAll();
};
