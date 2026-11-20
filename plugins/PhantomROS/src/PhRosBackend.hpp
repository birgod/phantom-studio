#pragma once

#include <device/depthcamera/PhDepthCamera.hpp>
#include <device/range/PhRange.hpp>
#include <device/sensor/PhSensor.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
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

// A message of any type as a tree of plain values: what the generic topic
// nodes read and write, and turn into JSON on the plugin's side. An object's
// fields keep the message definition's order.
struct PhRosValue {
  enum class Kind { Null, Bool, Int, UInt, Float, String, Array, Object };
  Kind kind = Kind::Null;
  bool boolean = false;
  int64_t integer = 0;
  uint64_t unsignedInteger = 0;
  double real = 0.0;
  std::string text;
  std::vector<PhRosValue> items;                          // Array
  std::vector<std::pair<std::string, PhRosValue>> fields; // Object

  static PhRosValue ofBool(bool value) {
    PhRosValue v;
    v.kind = Kind::Bool;
    v.boolean = value;
    return v;
  }
  static PhRosValue ofInt(int64_t value) {
    PhRosValue v;
    v.kind = Kind::Int;
    v.integer = value;
    return v;
  }
  static PhRosValue ofUInt(uint64_t value) {
    PhRosValue v;
    v.kind = Kind::UInt;
    v.unsignedInteger = value;
    return v;
  }
  static PhRosValue ofFloat(double value) {
    PhRosValue v;
    v.kind = Kind::Float;
    v.real = value;
    return v;
  }
  static PhRosValue ofString(std::string value) {
    PhRosValue v;
    v.kind = Kind::String;
    v.text = std::move(value);
    return v;
  }
  static PhRosValue array() {
    PhRosValue v;
    v.kind = Kind::Array;
    return v;
  }
  static PhRosValue object() {
    PhRosValue v;
    v.kind = Kind::Object;
    return v;
  }

  // An object's field, or null.
  const PhRosValue *field(const std::string &name) const {
    for (const auto &[key, value] : fields)
      if (key == name)
        return &value;
    return nullptr;
  }
  bool isNumber() const {
    return kind == Kind::Int || kind == Kind::UInt || kind == Kind::Float ||
           kind == Kind::Bool;
  }
  double asDouble() const {
    switch (kind) {
    case Kind::Bool:
      return boolean ? 1.0 : 0.0;
    case Kind::Int:
      return static_cast<double>(integer);
    case Kind::UInt:
      return static_cast<double>(unsignedInteger);
    case Kind::Float:
      return real;
    default:
      return 0.0;
    }
  }
};

// How a publisher offers its messages. A subscription asks for nothing: it
// takes what the topic's publishers offer, so it matches them.
enum class PhRosQos {
  Default,    // reliable, the last 10 kept: commands, state
  SensorData, // best effort, the last 5: a stream where only "now" matters
  Latched,    // reliable and kept for whoever subscribes later: a map, a
              // robot description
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

// A topic advertised to publish on, in any message type.
class PhRosPublisher : public PhRosHandle {
public:
  // Sends `message`: fields it leaves out keep their defaults, so a partial
  // one ({"linear": {"x": 0.5}}) is a whole Twist. False with `error` when a
  // value does not fit its field. The graph's thread, or any.
  virtual bool publish(const PhRosValue &message, std::string &error) = 0;
  // Sends a message already serialized as rmw writes it (CDR, with its
  // encapsulation header): what a sample made into bytes on the plugin's side
  // is, without a tree of values for every cell of a map. Any thread.
  virtual bool publishSerialized(std::span<const std::byte> message,
                                 std::string &error) = 0;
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

  // ── Messages of any type ───────────────────────────────────────────────
  // Read and written through the type's introspection, so any message an
  // installed package defines works without the plugin knowing it.

  // Every message type the installation defines, "geometry_msgs/msg/Twist".
  virtual std::vector<std::string> messageTypes() const = 0;
  // A message of `type` as it is freshly made: every field at its default.
  // What shows which fields there are. None with `error` for an unknown type.
  virtual std::optional<PhRosValue>
  defaultMessage(const std::string &type, std::string &error) const = 0;
  // Every message on `topic`, as values. `type` empty takes the type the
  // graph carries the topic in, which fails while it carries it in none
  // yet. The QoS follows the topic's publishers, so their messages arrive
  // whatever they offer -- latched ones included.
  virtual std::unique_ptr<PhRosHandle>
  subscribeMessage(const std::string &topic, const std::string &type,
                   std::function<void(PhRosValue)> sink,
                   std::string &error) = 0;
  // A publisher on `topic` in `type` (empty: the type the graph carries the
  // topic in).
  virtual std::unique_ptr<PhRosPublisher> advertise(const std::string &topic,
                                                    const std::string &type,
                                                    PhRosQos qos,
                                                    std::string &error) = 0;

  // ── TF ─────────────────────────────────────────────────────────────────
  // What /tf and /tf_static have said so far, as this process has heard it.

  // Every frame named in it.
  virtual std::vector<std::string> tfFrames() const = 0;
  // Where `source` is in `target`, as the newest transforms put it: the
  // matrix that takes a point in `source` to `target` (ROS's frames, right
  // handed, metres). None when the two are not connected yet.
  virtual std::optional<PhMatrix4f>
  lookupTransform(const std::string &target,
                  const std::string &source) const = 0;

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
  // nav_msgs/Odometry: where the robot's base is, in a scene's axes
  // (phRosOdometry).
  virtual std::unique_ptr<PhRosHandle>
  subscribeOdometry(const std::string &topic,
                    std::function<void(PhPoseFrame)> sink,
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
