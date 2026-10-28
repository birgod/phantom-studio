#pragma once

#include <PhDeviceResource.hpp>
#include <memory>
#include <string>
#include <vector>

// A ROS 2 device as a project asset (New Asset > Device > ROS Device): the
// nodes that drive it, run inside Phantom Studio, and the topics they publish,
// as sensors. Everything that reads a sensor -- graph nodes, the 3D Sensor
// component, a Media Player in 2D -- works with it unchanged, so a ROS camera
// driver is used exactly as a RealSense is.
//
// Nodes are composable nodes from the installation's packages (what `ros2
// component types` lists), loaded the way `ros2 component load` loads them:
// "node" with "nodeArguments", plus any more in "moreNodes", one per line as
// "<class> <arguments>". Arguments are ROS's own: "-r image:=/cam/image -p
// frequency:=30.0". What cannot be loaded that way -- a Python node, a launch
// file -- runs as a child process from "processes", one command per line as a
// ROS shell takes it ("ros2 run demo_nodes_py talker"). A device may also run
// nothing at all and only read topics something else on the network
// publishes.
//
// Sensors, as their topic is set:
//   "Camera"  sensor_msgs/Image (+ CameraInfo), RGB8 / RGBA8 / R8
//   "Depth"   sensor_msgs/Image 16UC1 or 32FC1 (+ CameraInfo), R32F metres
//   "IMU"     sensor_msgs/Imu, every sample kept
//   "Range"   sensor_msgs/Range
//   "Scan"    sensor_msgs/LaserScan, a planar scan
//   "Points"  sensor_msgs/PointCloud2, a 3D scan in the cloud's frame
// A camera's info topic left empty is its image topic's sibling camera_info
// (/camera/image_raw -> /camera/camera_info), the image_transport convention.
//
// With a device frame set ("base_link"), each sensor sits where TF puts the
// frame its messages are stamped in, kept up to date while the device runs: a
// robot's sensors appear in the 3D view as they are mounted. The device's
// origin is that frame; where the robot is in the world is for its node.
//
// The device runs while anything uses the asset: its nodes load, its
// processes start, its topics are subscribed; with the last user they all
// stop.
class PhRosDeviceResource : public PhDeviceResource {
public:
  // The running part and its settings. Public so the module's registry of
  // live devices (stopAll) can hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhRosDeviceResource();
  ~PhRosDeviceResource() override;

  // ── Nodes ──────────────────────────────────────────────────────────────
  std::string getNode() const;
  void setNode(const std::string &className);
  std::string getNodeArguments() const;
  void setNodeArguments(const std::string &arguments);
  std::string getMoreNodes() const;
  void setMoreNodes(const std::string &lines);
  // Commands run as child processes (PhRosProcess), one per line: what is
  // not a composable node -- Python nodes, launch files, plain executables.
  std::string getProcesses() const;
  void setProcesses(const std::string &lines);
  // Installed composable nodes, "class\tclass (package)" per line, none first
  // (options_method). Starts ROS to ask.
  std::string getNodeListStr() const;

  // ── Topics ─────────────────────────────────────────────────────────────
  std::string getCameraTopic() const;
  void setCameraTopic(const std::string &topic);
  std::string getCameraInfoTopic() const;
  void setCameraInfoTopic(const std::string &topic);
  std::string getDepthTopic() const;
  void setDepthTopic(const std::string &topic);
  std::string getDepthInfoTopic() const;
  void setDepthInfoTopic(const std::string &topic);
  std::string getImuTopic() const;
  void setImuTopic(const std::string &topic);
  std::string getRangeTopic() const;
  void setRangeTopic(const std::string &topic);
  std::string getScanTopic() const;
  void setScanTopic(const std::string &topic);
  std::string getPointsTopic() const;
  void setPointsTopic(const std::string &topic);

  // The topics this device's nodes are remapped onto ("-r image:=/cam/image"),
  // fully qualified: what they will publish once the device runs.
  std::vector<std::string> getRemappedTopics() const;

  // Topics of each type, "topic\ttopic" per line, none first (options_method):
  // what the graph carries, then getRemappedTopics(). Start ROS to ask; a topic
  // set but not (yet) seen stays listed. Suggestions -- the field also takes a
  // typed name.
  std::string getImageTopicListStr() const;
  std::string getCameraInfoTopicListStr() const;
  std::string getImuTopicListStr() const;
  std::string getRangeTopicListStr() const;
  std::string getScanTopicListStr() const;
  std::string getPointsTopicListStr() const;

  // ── Placement ──────────────────────────────────────────────────────────
  // The TF frame the device sits at ("base_link"); empty places nothing.
  std::string getDeviceFrame() const;
  void setDeviceFrame(const std::string &frame);
  // The frames TF has named, "frame\tframe" per line, none first
  // (options_method).
  std::string getTfFrameListStr() const;

  // A sensor's pose as the engine holds it (PhSensor::toDevice), from where
  // TF puts the frame it is stamped in relative to the device's frame. The
  // device frame is the optical one (x right, y down, z forward); ROS's base
  // frame is x forward, y left, z up; the sensor's own frame, whatever its
  // convention (an optical frame for a camera, x forward for a scanner),
  // stays as TF names it.
  static PhMatrix4f rosToDevice(const PhMatrix4f &sensorToBase);

  // What the device is doing: running, or what keeps it from it.
  std::string getStatus() const;

  // Splits one line of node arguments the way a shell would: on whitespace,
  // with double quotes keeping a value with spaces in one piece.
  static std::vector<std::string> splitArguments(const std::string &line);
  // The camera_info beside an image topic: its last name replaced.
  static std::string siblingCameraInfo(const std::string &imageTopic);

  // Stop every device this module is running. Called by the plugin before it
  // is unloaded: their subscriptions call into this module.
  static void stopAll();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  void declareSensors();
  void configured(const char *property, bool redeclare);
};
