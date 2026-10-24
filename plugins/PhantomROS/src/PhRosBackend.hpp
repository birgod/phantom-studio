#pragma once

#include <PhSensor.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// What the plugin asks of ROS. Implemented by PhantomROSBridge (bridge/), the
// one module that links rclcpp; the plugin module itself links only the
// engine, so it loads -- and keeps the project's ROS assets intact -- on a
// machine without ROS, and maps the bridge only once it has found an
// installation (PhRosRuntime).
//
// Both modules come out of the same build with the same compiler, so standard
// library types cross between them as they do between the engine and any
// plugin. Nothing here names an rclcpp type.

// Severity of a line ROS (or the bridge) logs, as rcutils grades it.
enum class PhRosLogLevel { Debug, Info, Warn, Error };

struct PhRosConfig {
  // ROS_DOMAIN_ID; negative leaves it to the environment (0 when unset).
  int domainId = -1;
  // Phantom Studio's own node: the one every topic of a device is read by.
  std::string nodeName = "phantom_studio";
  // Where ROS's own log lines go. The bridge cannot write to the engine's log
  // itself: the ROS include path carries another spdlog than the engine's.
  std::function<void(PhRosLogLevel, const std::string &)> log;
};

struct PhRosTopic {
  std::string name;               // fully qualified: "/camera/image_raw"
  std::vector<std::string> types; // "sensor_msgs/msg/Image"
};

// A composable node an installed package offers (the ament index's
// rclcpp_components resources), as `ros2 component types` lists them.
struct PhRosComponentType {
  std::string package;   // "image_tools"
  std::string className; // "image_tools::Cam2Image"
};

// Something running in ROS on behalf of the plugin: a loaded node, a
// subscription. Destroying the handle ends it. Safe to destroy after the
// backend has stopped, though not after it is deleted.
class PhRosHandle {
public:
  virtual ~PhRosHandle() = default;

  // For a subscription: the TF frame its messages are stamped in (the newest
  // one's header.frame_id), which is where its sensor sits. Empty before the
  // first message, and for anything else. Any thread.
  virtual std::string frameId() const { return {}; }
};

class PhRosBackend {
public:
  virtual ~PhRosBackend() = default;

  // ROS up in this process: a context of its own (no global rclcpp::init, so
  // no signal handlers are taken over), an executor thread and the studio's
  // node. False with the reason in `error`.
  virtual bool start(const PhRosConfig &config, std::string &error) = 0;
  // Everything down: the executor stops, every node still loaded is removed.
  // Handles the plugin still holds become inert.
  virtual void stop() = 0;
  virtual bool isRunning() const = 0;

  // The ROS graph as this process sees it, local nodes included. Discovery
  // takes a moment, so right after start() it may still be filling in.
  virtual std::vector<PhRosTopic> topics() const = 0;
  // Every composable node the installation offers.
  virtual std::vector<PhRosComponentType> componentTypes() const = 0;

  // ── TF ─────────────────────────────────────────────────────────────────
  // What /tf and /tf_static have said so far, as this process has heard it.

  // Every frame named in it.
  virtual std::vector<std::string> tfFrames() const = 0;
  // Where `source` is in `target`, as the newest transforms put it: the
  // matrix that takes a point in `source` to `target` (ROS's frames, right
  // handed, metres). None when the two are not connected yet.
  virtual std::optional<PhMatrix4f> lookupTransform(const std::string &target,
                                                    const std::string &source)
      const = 0;

  // Loads a composable node into this process, the way `ros2 component load`
  // does into a container. `arguments` are what would follow the executable on
  // a command line: "--ros-args -r image:=/cam/image -p frequency:=30.0".
  virtual std::unique_ptr<PhRosHandle>
  loadComponent(const std::string &className,
                const std::vector<std::string> &arguments,
                std::string &error) = 0;

  // ── Topics as sensor samples ──────────────────────────────────────────
  // Each subscribes with the sensor-data QoS (best effort, which receives from
  // reliable publishers too) and hands every message over converted, on the
  // executor's thread. A topic the graph already carries with another type is
  // refused rather than subscribed.

  // sensor_msgs/Image, colour or monochrome; intrinsics from the newest
  // sensor_msgs/CameraInfo on `infoTopic` (empty: none).
  virtual std::unique_ptr<PhRosHandle>
  subscribeCamera(const std::string &imageTopic, const std::string &infoTopic,
                  std::function<void(PhCameraFrame)> sink,
                  std::string &error) = 0;
  // sensor_msgs/Image in 16UC1 (millimetres) or 32FC1 (metres).
  virtual std::unique_ptr<PhRosHandle>
  subscribeDepth(const std::string &imageTopic, const std::string &infoTopic,
                 std::function<void(PhDepthFrame)> sink,
                 std::string &error) = 0;
  // sensor_msgs/Imu.
  virtual std::unique_ptr<PhRosHandle>
  subscribeImu(const std::string &topic, std::function<void(PhImuFrame)> sink,
               std::string &error) = 0;
  // sensor_msgs/Range.
  virtual std::unique_ptr<PhRosHandle>
  subscribeRange(const std::string &topic,
                 std::function<void(PhRangeFrame)> sink,
                 std::string &error) = 0;
  // sensor_msgs/LaserScan.
  virtual std::unique_ptr<PhRosHandle>
  subscribeScan(const std::string &topic,
                std::function<void(PhLaserScanFrame)> sink,
                std::string &error) = 0;
  // sensor_msgs/PointCloud2, in the cloud's own frame.
  virtual std::unique_ptr<PhRosHandle>
  subscribePoints(const std::string &topic,
                  std::function<void(PhPointCloudFrame)> sink,
                  std::string &error) = 0;
};

// The bridge's one export.
#define PH_ROS_BACKEND_FACTORY "phRosCreateBackend"
using PhRosCreateBackendFn = PhRosBackend *(*)();
