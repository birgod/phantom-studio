#include "PhRosDeviceResource.hpp"

#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include <core/PhLog.hpp>
#include <reflection/PhReflection.hpp>
#include "PhRosBackend.hpp"
#include "PhRosProcess.hpp"
#include "PhRosRuntime.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

// How often the worker looks at its settings while running: the bound on how
// long an edit waits to apply.
constexpr auto kPollInterval = std::chrono::milliseconds(200);
// How long a device whose ROS would not start waits before trying again.
constexpr auto kRetryInterval = std::chrono::seconds(1);
// IMU samples kept on the sensor: a second at 500 Hz, so a graph that
// integrates them loses none between steps.
constexpr size_t kImuHistory = 512;

constexpr const char *kImageType = "sensor_msgs/msg/Image";
constexpr const char *kCameraInfoType = "sensor_msgs/msg/CameraInfo";
constexpr const char *kImuType = "sensor_msgs/msg/Imu";
constexpr const char *kRangeType = "sensor_msgs/msg/Range";
constexpr const char *kScanType = "sensor_msgs/msg/LaserScan";
constexpr const char *kPointsType = "sensor_msgs/msg/PointCloud2";
constexpr const char *kOdometryType = "nav_msgs/msg/Odometry";
// Odometry poses kept: a second at 64 Hz, for a reader that wants the one
// at a camera frame's instant.
constexpr size_t kOdometryHistory = 64;

// What the device runs. A change rebuilds it.
struct Config {
  std::string node;
  std::string nodeArguments;
  std::string moreNodes;
  std::string processes;
  std::string cameraTopic;
  std::string cameraInfoTopic;
  std::string depthTopic;
  std::string depthInfoTopic;
  std::string imuTopic;
  std::string rangeTopic;
  std::string scanTopic;
  std::string pointsTopic;
  std::string odometryTopic;
  std::string deviceFrame;

  bool operator==(const Config &) const = default;
};

// The sensors a config declares, created on the resource's thread and
// published into from ROS's.
struct Sensors {
  std::shared_ptr<PhCameraSensor> camera;
  std::shared_ptr<PhDepthSensor> depth;
  std::shared_ptr<PhImuSensor> imu;
  std::shared_ptr<PhRangeSensor> range;
  std::shared_ptr<PhLaserScanSensor> scan;
  std::shared_ptr<PhPointCloudSensor> points;
  std::shared_ptr<PhPoseSensor> odometry;
};

// A sensor and the subscription feeding it: where the subscription's messages
// are stamped is where the sensor is placed.
struct Placement {
  const PhRosHandle *subscription = nullptr;
  std::shared_ptr<PhSensor> sensor;
};

// One composable node to load: its class and its arguments.
struct NodeSpec {
  std::string className;
  std::vector<std::string> arguments;
};

std::vector<NodeSpec> nodesOf(const Config &config) {
  std::vector<NodeSpec> nodes;
  if (!config.node.empty())
    nodes.push_back({config.node, PhRosDeviceResource::splitArguments(
                                      config.nodeArguments)});
  std::istringstream lines(config.moreNodes);
  for (std::string line; std::getline(lines, line);) {
    auto words = PhRosDeviceResource::splitArguments(line);
    if (words.empty() || words.front().starts_with("#"))
      continue;
    NodeSpec spec{words.front(), {words.begin() + 1, words.end()}};
    nodes.push_back(std::move(spec));
  }
  return nodes;
}

// The commands to run as child processes, one per line; # starts a comment.
std::vector<std::string> processesOf(const Config &config) {
  std::vector<std::string> commands;
  std::istringstream lines(config.processes);
  for (std::string line; std::getline(lines, line);) {
    const size_t first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos || line[first] == '#')
      continue;
    const size_t last = line.find_last_not_of(" \t\r");
    commands.push_back(line.substr(first, last - first + 1));
  }
  return commands;
}
template <typename Frame>
std::function<void(Frame)> sinkFor(std::shared_ptr<PhSensorOf<Frame>> sensor) {
  return [sensor](Frame frame) { sensor->publish(std::move(frame)); };
}

// The topics a device's own nodes and processes are remapped onto ("-r
// image:=/cam/image" -> /cam/image). They exist only once the device is in
// use, so the graph cannot offer them before; this can. A relative name is
// placed in the node's namespace (__ns), as ROS would place it.
std::vector<std::string> remappedTopics(const Config &config) {
  std::vector<std::vector<std::string>> argumentLists;
  for (const NodeSpec &node : nodesOf(config))
    argumentLists.push_back(node.arguments);
  for (const std::string &command : processesOf(config))
    argumentLists.push_back(PhRosDeviceResource::splitArguments(command));

  std::vector<std::string> topics;
  for (const auto &arguments : argumentLists) {
    std::string ns = "/";
    std::vector<std::pair<std::string, std::string>> remaps;
    for (size_t i = 0; i + 1 < arguments.size(); ++i) {
      if (arguments[i] != "-r" && arguments[i] != "--remap")
        continue;
      const std::string &rule = arguments[++i];
      const size_t sep = rule.find(":=");
      if (sep == std::string::npos || sep == 0 || sep + 2 >= rule.size())
        continue;
      const std::string from = rule.substr(0, sep);
      const std::string to = rule.substr(sep + 2);
      if (from == "__ns")
        ns = to.starts_with('/') ? to : "/" + to;
      else if (!from.starts_with("__"))
        remaps.emplace_back(from, to);
    }
    if (!ns.ends_with('/'))
      ns += '/';
    for (const auto &[from, to] : remaps) {
      std::string topic = to.starts_with('/') ? to : ns + to;
      if (std::ranges::find(topics, topic) == topics.end())
        topics.push_back(std::move(topic));
    }
  }
  return topics;
}

// A topic dropdown (options_method): none first, then every topic of `type`
// the graph carries, then what the device's own nodes will publish; the
// chosen one stays listed when it is neither, so the panel still shows what
// is set. The list is a suggestion -- the field also takes a typed name.
std::string topicListStr(const char *type, const std::string &chosen,
                         const std::vector<std::string> &planned) {
  std::string list = "\t(none)";
  std::vector<std::string> listed;
  if (PhRosBackend *backend = PhRosRuntime::acquire())
    for (const PhRosTopic &topic : backend->topics())
      if (std::ranges::find(topic.types, type) != topic.types.end()) {
        list += "\n" + topic.name + "\t" + topic.name;
        listed.push_back(topic.name);
      }
  for (const std::string &topic : planned)
    if (std::ranges::find(listed, topic) == listed.end()) {
      list += "\n" + topic + "\t" + topic + "  (this device's nodes)";
      listed.push_back(topic);
    }
  if (!chosen.empty() && std::ranges::find(listed, chosen) == listed.end())
    list += "\n" + chosen + "\t" + chosen + "  (not seen)";
  return list;
}

} // namespace

struct PhRosDeviceResource::Impl {
  PhRosDeviceResource *owner = nullptr;

  mutable std::mutex mutex;
  Config config;
  uint64_t revision = 1;
  Sensors sensors;

  template <typename T> T get(T Config::*field) const {
    std::lock_guard<std::mutex> lock(mutex);
    return config.*field;
  }

  // False when nothing changed, so a setter only rebuilds on a real edit.
  bool assign(std::string Config::*field, const std::string &value) {
    std::lock_guard<std::mutex> lock(mutex);
    if (config.*field == value)
      return false;
    config.*field = value;
    ++revision;
    return true;
  }

  void startWorker() {
    owner->startWorker("PhRosDevice",
                       [this](std::stop_token stop) { run(stop); });
  }

  // Loads the nodes and starts the processes, then subscribes the topics --
  // the other way round a subscription would come up before the publisher it
  // reads. What could not
  // be done is returned, each part already logged; the rest runs regardless.
  static std::vector<std::string>
  build(PhRosBackend &backend, const Config &config, const Sensors &sensors,
        std::vector<std::unique_ptr<PhRosHandle>> &nodes,
        std::vector<std::unique_ptr<PhRosHandle>> &subscriptions,
        std::vector<Placement> &placements,
        std::vector<std::unique_ptr<PhRosProcess>> &processes) {
    std::vector<std::string> problems;
    auto failed = [&](const std::string &error) {
      PH_LOG_WARN("ROS device: {}", error);
      problems.push_back(error);
    };
    // A subscription, and the sensor it feeds to place by its frame.
    auto keep = [&](std::unique_ptr<PhRosHandle> handle,
                    std::shared_ptr<PhSensor> sensor,
                    const std::string &error) {
      if (!handle)
        return failed(error);
      placements.push_back({handle.get(), std::move(sensor)});
      subscriptions.push_back(std::move(handle));
    };

    // Back at the origin until TF says otherwise: a frame given up on leaves
    // no stale pose behind.
    for (const std::shared_ptr<PhSensor> &sensor :
         {std::static_pointer_cast<PhSensor>(sensors.camera),
          std::static_pointer_cast<PhSensor>(sensors.depth),
          std::static_pointer_cast<PhSensor>(sensors.imu),
          std::static_pointer_cast<PhSensor>(sensors.range),
          std::static_pointer_cast<PhSensor>(sensors.scan),
          std::static_pointer_cast<PhSensor>(sensors.points),
          std::static_pointer_cast<PhSensor>(sensors.odometry)})
      if (sensor)
        sensor->setToDevice(PhMatrix4f::Identity());

    for (const NodeSpec &spec : nodesOf(config)) {
      std::string error;
      if (auto node =
              backend.loadComponent(spec.className, spec.arguments, error))
        nodes.push_back(std::move(node));
      else
        failed(error);
    }
    // Said where it will be looked for: a Python process that cannot start
    // only says "failed to create process".
    if (!processesOf(config).empty())
      if (std::string problem =
              PhRosRuntime::pythonLauncherProblem(PhRosRuntime::rosRoot());
          !problem.empty())
        failed(problem);
    for (const std::string &command : processesOf(config)) {
      std::string error;
      auto process = std::make_unique<PhRosProcess>();
      if (process->start(command, PhRosRuntime::rosRoot(),
                         PhRosRuntime::domainId(), error))
        processes.push_back(std::move(process));
      else
        failed(error);
    }

    // A camera's info topic, set or implied. An implied one that cannot be
    // read (another type, a bad name) is dropped rather than taking the
    // picture with it.
    auto imageWithInfo = [&](const std::string &image, const std::string &info,
                             std::shared_ptr<PhSensor> sensor, auto subscribe) {
      std::string error;
      const bool implied = info.empty();
      auto handle = subscribe(
          image, implied ? PhRosDeviceResource::siblingCameraInfo(image) : info,
          error);
      if (!handle && implied) {
        error.clear();
        handle = subscribe(image, std::string(), error);
      }
      keep(std::move(handle), std::move(sensor), error);
    };

    if (sensors.camera && !config.cameraTopic.empty())
      imageWithInfo(config.cameraTopic, config.cameraInfoTopic, sensors.camera,
                    [&](const std::string &image, const std::string &info,
                        std::string &error) {
                      return backend.subscribeCamera(
                          image, info, sinkFor(sensors.camera), error);
                    });
    if (sensors.depth && !config.depthTopic.empty())
      imageWithInfo(config.depthTopic, config.depthInfoTopic, sensors.depth,
                    [&](const std::string &image, const std::string &info,
                        std::string &error) {
                      return backend.subscribeDepth(
                          image, info, sinkFor(sensors.depth), error);
                    });
    if (sensors.imu && !config.imuTopic.empty()) {
      std::string error;
      keep(backend.subscribeImu(config.imuTopic, sinkFor(sensors.imu), error),
           sensors.imu, error);
    }
    if (sensors.range && !config.rangeTopic.empty()) {
      std::string error;
      keep(backend.subscribeRange(config.rangeTopic, sinkFor(sensors.range),
                                  error),
           sensors.range, error);
    }
    if (sensors.scan && !config.scanTopic.empty()) {
      std::string error;
      keep(
          backend.subscribeScan(config.scanTopic, sinkFor(sensors.scan), error),
          sensors.scan, error);
    }
    if (sensors.points && !config.pointsTopic.empty()) {
      std::string error;
      keep(backend.subscribePoints(config.pointsTopic, sinkFor(sensors.points),
                                   error),
           sensors.points, error);
    }
    // Not placed by its frame: it says where the robot is, not where a
    // sensor sits on it.
    if (sensors.odometry && !config.odometryTopic.empty()) {
      std::string error;
      if (auto handle = backend.subscribeOdometry(
              config.odometryTopic, sinkFor(sensors.odometry), error))
        subscriptions.push_back(std::move(handle));
      else
        failed(error);
    }
    return problems;
  }

  // Each sensor at the transform from the device's frame to the frame its
  // messages are stamped in, as TF has it now. Asked every poll: a static
  // transform arrives once and late, a mount on a moving joint keeps moving.
  static void place(const PhRosBackend &backend, const std::string &deviceFrame,
                    const std::vector<Placement> &placements) {
    for (const Placement &placement : placements) {
      const std::string frame = placement.subscription->frameId();
      if (frame.empty())
        continue;
      if (auto transform = backend.lookupTransform(deviceFrame, frame))
        placement.sensor->setToDevice(
            PhRosDeviceResource::rosToDevice(*transform));
    }
  }

  // The worker: bring the device up when it is used, rebuild it when its
  // settings change, keep its sensors where TF says they are, and keep trying
  // while ROS will not start.
  void run(std::stop_token stop) {
    std::vector<std::unique_ptr<PhRosHandle>> nodes;
    std::vector<std::unique_ptr<PhRosHandle>> subscriptions;
    std::vector<Placement> placements;
    std::vector<std::unique_ptr<PhRosProcess>> processes;
    PhRosBackend *backend = nullptr;
    PhDiagnostic builtStatus;
    bool built = false;
    uint64_t builtRevision = 0;
    std::string deviceFrame;
    auto nextAttempt = Clock::time_point{};

    auto wait = [&](std::chrono::milliseconds duration) {
      owner->waitWorker(stop, duration);
    };
    // Subscriptions before the nodes and processes they read from.
    auto teardown = [&] {
      placements.clear();
      subscriptions.clear();
      nodes.clear();
      processes.clear();
      built = false;
      owner->setStreaming(false);
    };

    while (!stop.stop_requested()) {
      Config current;
      Sensors currentSensors;
      uint64_t currentRevision;
      {
        std::lock_guard<std::mutex> lock(mutex);
        current = config;
        currentSensors = sensors;
        currentRevision = revision;
      }

      if (built && currentRevision != builtRevision)
        teardown();

      if (!built) {
        if (Clock::now() < nextAttempt) {
          wait(kPollInterval);
          continue;
        }
        backend = PhRosRuntime::acquire();
        if (!backend) {
          owner->status().error(PhRosRuntime::status());
          nextAttempt = Clock::now() + kRetryInterval;
          continue;
        }
        const auto problems = build(*backend, current, currentSensors, nodes,
                                    subscriptions, placements, processes);
        built = true;
        builtRevision = currentRevision;
        deviceFrame = current.deviceFrame;
        builtStatus = PhDiagnostic::ok("Running.");
        if (!problems.empty()) {
          builtStatus = PhDiagnostic::warning("Running, but");
          for (size_t i = 0; i < problems.size(); ++i)
            builtStatus.message += (i ? "; " : " ") + problems[i];
          builtStatus.message += ".";
        }
        owner->setStreaming(true);
      }
      if (!deviceFrame.empty())
        place(*backend, deviceFrame, placements);
      // A process that ended by itself stays ended -- a crash loop would only
      // fill the log -- and says so until the settings change.
      PhDiagnostic now = builtStatus;
      for (const auto &process : processes)
        if (auto code = process->exitCode()) {
          now.severity = PhSeverity::Warning;
          now.message += " '" + process->command() + "' exited with code " +
                         std::to_string(*code) + ".";
        }
      owner->status().report(std::move(now));
      wait(kPollInterval);
    }
    teardown();
  }
};

PhRosDeviceResource::PhRosDeviceResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  declareSensors();
}

PhRosDeviceResource::~PhRosDeviceResource() { stopWorker(); }

void PhRosDeviceResource::onEnable() { _impl->startWorker(); }

void PhRosDeviceResource::onDisable() { stopWorker(); }

void PhRosDeviceResource::declareSensors() {
  Sensors sensors;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    const Config &config = _impl->config;
    // Kept across a redeclaration when still wanted, so a consumer holding one
    // keeps receiving from it.
    const Sensors &old = _impl->sensors;
    if (!config.cameraTopic.empty())
      sensors.camera =
          old.camera ? old.camera : std::make_shared<PhCameraSensor>("Camera");
    if (!config.depthTopic.empty())
      sensors.depth =
          old.depth ? old.depth : std::make_shared<PhDepthSensor>("Depth");
    if (!config.imuTopic.empty())
      sensors.imu =
          old.imu ? old.imu : std::make_shared<PhImuSensor>("IMU", kImuHistory);
    if (!config.rangeTopic.empty())
      sensors.range =
          old.range ? old.range : std::make_shared<PhRangeSensor>("Range");
    if (!config.scanTopic.empty())
      sensors.scan =
          old.scan ? old.scan : std::make_shared<PhLaserScanSensor>("Scan");
    if (!config.pointsTopic.empty())
      sensors.points = old.points
                           ? old.points
                           : std::make_shared<PhPointCloudSensor>("Points");
    if (!config.odometryTopic.empty())
      sensors.odometry =
          old.odometry
              ? old.odometry
              : std::make_shared<PhPoseSensor>("Odometry", kOdometryHistory);
    _impl->sensors = sensors;
  }
  std::vector<std::shared_ptr<PhSensor>> declared;
  for (const std::shared_ptr<PhSensor> &sensor :
       {std::static_pointer_cast<PhSensor>(sensors.camera),
        std::static_pointer_cast<PhSensor>(sensors.depth),
        std::static_pointer_cast<PhSensor>(sensors.imu),
        std::static_pointer_cast<PhSensor>(sensors.range),
        std::static_pointer_cast<PhSensor>(sensors.scan),
        std::static_pointer_cast<PhSensor>(sensors.points),
        std::static_pointer_cast<PhSensor>(sensors.odometry)})
    if (sensor)
      declared.push_back(sensor);
  setSensors(std::move(declared));
}

// A setting that changes what runs: the worker rebuilds, and the sensors are
// redeclared when it adds or removes one.
void PhRosDeviceResource::configured(const char *property, bool redeclare) {
  if (redeclare)
    declareSensors();
  wakeWorker();
  notifyPropertyChanged(property);
}

std::vector<std::string>
PhRosDeviceResource::splitArguments(const std::string &line) {
  std::vector<std::string> words;
  std::string word;
  bool quoted = false, inWord = false;
  for (char c : line) {
    if (c == '"') {
      quoted = !quoted;
      inWord = true;
    } else if (!quoted && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) {
      if (inWord)
        words.push_back(std::move(word));
      word.clear();
      inWord = false;
    } else {
      word += c;
      inWord = true;
    }
  }
  if (inWord)
    words.push_back(std::move(word));
  return words;
}

std::string
PhRosDeviceResource::siblingCameraInfo(const std::string &imageTopic) {
  const size_t slash = imageTopic.find_last_of('/');
  if (slash == std::string::npos)
    return "camera_info";
  return imageTopic.substr(0, slash + 1) + "camera_info";
}

std::string PhRosDeviceResource::getNodeListStr() const {
  std::string list = "\t(none)";
  const std::string chosen = getNode();
  bool listed = chosen.empty();
  if (PhRosBackend *backend = PhRosRuntime::acquire()) {
    auto types = backend->componentTypes();
    std::ranges::sort(types, {}, &PhRosComponentType::className);
    for (const PhRosComponentType &type : types) {
      list += "\n" + type.className + "\t" + type.className + "  (" +
              type.package + ")";
      listed = listed || type.className == chosen;
    }
  }
  if (!listed)
    list += "\n" + chosen + "\t" + chosen + " (not installed)";
  return list;
}

PhMatrix4f PhRosDeviceResource::rosToDevice(const PhMatrix4f &sensorToBase) {
  // The base frame's axes re-expressed optically: device x (right) is the
  // base's -y (left), device y (down) its -z (up), device z (forward) its x.
  // A rotation (no mirror): both conventions are right handed.
  PhMatrix4f baseToDevice = PhMatrix4f::Zero();
  baseToDevice(0, 1) = -1.0f;
  baseToDevice(1, 2) = -1.0f;
  baseToDevice(2, 0) = 1.0f;
  baseToDevice(3, 3) = 1.0f;
  return baseToDevice * sensorToBase;
}

std::string PhRosDeviceResource::getTfFrameListStr() const {
  std::string list = "\t(none)";
  const std::string chosen = getDeviceFrame();
  bool listed = chosen.empty();
  if (PhRosBackend *backend = PhRosRuntime::acquire()) {
    auto frames = backend->tfFrames();
    std::ranges::sort(frames);
    for (const std::string &frame : frames) {
      list += "\n" + frame + "\t" + frame;
      listed = listed || frame == chosen;
    }
  }
  if (!listed)
    list += "\n" + chosen + "\t" + chosen + "  (not seen)";
  return list;
}

std::vector<std::string> PhRosDeviceResource::getRemappedTopics() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return remappedTopics(_impl->config);
}

std::string PhRosDeviceResource::getImageTopicListStr() const {
  // One list serves both pictures: which is colour and which is depth is the
  // encoding's to say, not the type's.
  return topicListStr(kImageType, getCameraTopic(), getRemappedTopics());
}
std::string PhRosDeviceResource::getCameraInfoTopicListStr() const {
  return topicListStr(kCameraInfoType, getCameraInfoTopic(),
                      getRemappedTopics());
}
std::string PhRosDeviceResource::getImuTopicListStr() const {
  return topicListStr(kImuType, getImuTopic(), getRemappedTopics());
}
std::string PhRosDeviceResource::getRangeTopicListStr() const {
  return topicListStr(kRangeType, getRangeTopic(), getRemappedTopics());
}
std::string PhRosDeviceResource::getScanTopicListStr() const {
  return topicListStr(kScanType, getScanTopic(), getRemappedTopics());
}
std::string PhRosDeviceResource::getPointsTopicListStr() const {
  return topicListStr(kPointsType, getPointsTopic(), getRemappedTopics());
}
std::string PhRosDeviceResource::getOdometryTopicListStr() const {
  return topicListStr(kOdometryType, getOdometryTopic(), getRemappedTopics());
}

#define PH_ROS_DEVICE_FIELD(Name, field, redeclare)                            \
  std::string PhRosDeviceResource::get##Name() const {                         \
    return _impl->get(&Config::field);                                         \
  }                                                                            \
  void PhRosDeviceResource::set##Name(const std::string &value) {              \
    if (_impl->assign(&Config::field, value))                                  \
      configured(#field, redeclare);                                           \
  }

PH_ROS_DEVICE_FIELD(Node, node, false)
PH_ROS_DEVICE_FIELD(NodeArguments, nodeArguments, false)
PH_ROS_DEVICE_FIELD(MoreNodes, moreNodes, false)
PH_ROS_DEVICE_FIELD(Processes, processes, false)
PH_ROS_DEVICE_FIELD(CameraTopic, cameraTopic, true)
PH_ROS_DEVICE_FIELD(CameraInfoTopic, cameraInfoTopic, false)
PH_ROS_DEVICE_FIELD(DepthTopic, depthTopic, true)
PH_ROS_DEVICE_FIELD(DepthInfoTopic, depthInfoTopic, false)
PH_ROS_DEVICE_FIELD(ImuTopic, imuTopic, true)
PH_ROS_DEVICE_FIELD(RangeTopic, rangeTopic, true)
PH_ROS_DEVICE_FIELD(ScanTopic, scanTopic, true)
PH_ROS_DEVICE_FIELD(PointsTopic, pointsTopic, true)
PH_ROS_DEVICE_FIELD(OdometryTopic, odometryTopic, true)
PH_ROS_DEVICE_FIELD(DeviceFrame, deviceFrame, false)

#undef PH_ROS_DEVICE_FIELD

PH_REGISTRATION {
  using R = PhRosDeviceResource;
  PhType<R>("RosDeviceResource")
      .module("ROS")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      // A picture to preview live, and so a source for a Media Player.
      .type_meta(PhMeta::AssetPreview, "media")
      .method("getTfFrameListStr", &R::getTfFrameListStr)
      .property("deviceFrame", &R::getDeviceFrame, &R::setDeviceFrame)
      .meta("options_method", "getTfFrameListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The TF frame the device sits at (base_link). Each sensor is then "
            "placed at the transform from it to the frame its messages are "
            "stamped in, as /tf and /tf_static say -- a robot's camera and "
            "LiDAR shown where they are mounted. Empty leaves every sensor "
            "at the device's origin.")
      .method("getNodeListStr", &R::getNodeListStr)
      .property("node", &R::getNode, &R::setNode)
      .meta("options_method", "getNodeListStr")
      .meta(PhMeta::Description,
            "A composable node to run inside Phantom Studio while the device "
            "is in use, as `ros2 component load` would: a driver, a filter, a "
            "player.")
      .property("nodeArguments", &R::getNodeArguments, &R::setNodeArguments)
      .meta(PhMeta::Description,
            "The node's ROS arguments: remappings and parameters, \"-r "
            "image:=/camera/image -p frequency:=30.0 -r __node:=camera\".")
      .property("moreNodes", &R::getMoreNodes, &R::setMoreNodes)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "More nodes to run, one per line: the component's class, then its "
            "arguments (\"tf2_ros::StaticTransformBroadcasterNode -p "
            "frame_id:=map\"). Lines starting with # are skipped.")
      .property("processes", &R::getProcesses, &R::setProcesses)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "Commands to run as child processes while the device is in use, "
            "one per line, as in a ROS shell: \"ros2 run demo_nodes_py "
            "talker\", \"ros2 launch pkg file.launch.py\". For Python nodes, "
            "launch files and anything that is not a composable node. Each "
            "ends -- with everything it started -- when the device stops. "
            "Lines starting with # are skipped.")
      .method("getImageTopicListStr", &R::getImageTopicListStr)
      .method("getCameraInfoTopicListStr", &R::getCameraInfoTopicListStr)
      .method("getImuTopicListStr", &R::getImuTopicListStr)
      .method("getRangeTopicListStr", &R::getRangeTopicListStr)
      .method("getScanTopicListStr", &R::getScanTopicListStr)
      .method("getPointsTopicListStr", &R::getPointsTopicListStr)
      .method("getOdometryTopicListStr", &R::getOdometryTopicListStr)
      .property("cameraTopic", &R::getCameraTopic, &R::setCameraTopic)
      .meta("options_method", "getImageTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "sensor_msgs/Image to offer as the Camera sensor (rgb8, bgr8, "
            "rgba8, bgra8, mono8, mono16).")
      .property("cameraInfoTopic", &R::getCameraInfoTopic,
                &R::setCameraInfoTopic)
      .meta("options_method", "getCameraInfoTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "sensor_msgs/CameraInfo with the camera's intrinsics. Empty takes "
            "the camera_info beside the image topic.")
      .property("depthTopic", &R::getDepthTopic, &R::setDepthTopic)
      .meta("options_method", "getImageTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "sensor_msgs/Image to offer as the Depth sensor: 16UC1 "
            "millimetres or 32FC1 metres.")
      .property("depthInfoTopic", &R::getDepthInfoTopic, &R::setDepthInfoTopic)
      .meta("options_method", "getCameraInfoTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "sensor_msgs/CameraInfo for the depth image. Empty takes the "
            "camera_info beside the depth topic.")
      .property("imuTopic", &R::getImuTopic, &R::setImuTopic)
      .meta("options_method", "getImuTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, "sensor_msgs/Imu to offer as the IMU sensor.")
      .property("rangeTopic", &R::getRangeTopic, &R::setRangeTopic)
      .meta("options_method", "getRangeTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "sensor_msgs/Range to offer as the Range sensor.")
      .property("scanTopic", &R::getScanTopic, &R::setScanTopic)
      .meta("options_method", "getScanTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "sensor_msgs/LaserScan to offer as the Scan sensor (a planar "
            "LiDAR).")
      .property("pointsTopic", &R::getPointsTopic, &R::setPointsTopic)
      .meta("options_method", "getPointsTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "sensor_msgs/PointCloud2 to offer as the Points sensor (a 3D "
            "LiDAR, or any cloud).")
      .property("odometryTopic", &R::getOdometryTopic, &R::setOdometryTopic)
      .meta("options_method", "getOdometryTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "nav_msgs/Odometry to offer as the Odometry sensor: where the "
            "robot's base is by its legs' or wheels' count, in a scene's axes "
            "(its forward +z). What a SLAM carries on with where it cannot "
            "see.");
}
