#include "PhRosBackend.hpp"
#include "PhRosConvert.hpp"
#include <Eigen/Core>
#include <ament_index_cpp/get_resource.hpp>
#include <ament_index_cpp/get_resources.hpp>
#include <atomic>
#include <class_loader/class_loader.hpp>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <mutex>
#include <rcl/validate_topic_name.h>
#include <rclcpp/rclcpp.hpp>
#include <rclcpp_components/node_factory.hpp>
#include <rcutils/logging.h>
#include <rmw/validate_node_name.h>
#include <sstream>
#include <tf2/exceptions.hpp>
#include <tf2_ros/buffer.hpp>
#include <tf2_ros/transform_listener.hpp>
#include <thread>

// The ROS include path carries the ROS distribution's own third-party headers;
// the engine's sensor types must still be built against the engine's Eigen.
// (Eigen keeps WORLD at 3 forever; 5.x is MAJOR 5, 3.4 is MAJOR 4.)
static_assert(EIGEN_MAJOR_VERSION >= 5,
              "PhantomROSBridge picked up another Eigen than the engine's");

#if defined(_WIN32)
#define PH_ROS_BRIDGE_EXPORT extern "C" __declspec(dllexport)
#else
#define PH_ROS_BRIDGE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {

// ── Logging ─────────────────────────────────────────────────────────────
// rcutils has one output handler per process, so this is the one place ROS's
// log lines leave from: on to whatever the running backend was given.

std::mutex g_logMutex;
std::function<void(PhRosLogLevel, const std::string &)> g_log;

void log(PhRosLogLevel level, const std::string &line) {
  std::lock_guard<std::mutex> lock(g_logMutex);
  if (g_log)
    g_log(level, line);
}

void forwardRosLog(const rcutils_log_location_t *, int severity,
                   const char *name, rcutils_time_point_value_t,
                   const char *format, va_list *args) {
  char text[2048];
  va_list copy;
  va_copy(copy, *args);
  std::vsnprintf(text, sizeof text, format, copy);
  va_end(copy);
  PhRosLogLevel level = PhRosLogLevel::Debug;
  if (severity >= RCUTILS_LOG_SEVERITY_ERROR)
    level = PhRosLogLevel::Error;
  else if (severity >= RCUTILS_LOG_SEVERITY_WARN)
    level = PhRosLogLevel::Warn;
  else if (severity >= RCUTILS_LOG_SEVERITY_INFO)
    level = PhRosLogLevel::Info;
  log(level, std::string("[") + (name ? name : "") + "] " + text);
}

// ── Running ROS ─────────────────────────────────────────────────────────

// One start()..stop(): what handles reach back to. They hold it weakly, so a
// handle the plugin drops after stop() finds nothing left to undo.
struct Ros {
  std::shared_ptr<rclcpp::Context> context;
  std::shared_ptr<rclcpp::Node> node;
  std::shared_ptr<rclcpp::executors::MultiThreadedExecutor> executor;
  std::thread spinner;
  // /tf and /tf_static as heard by the studio's node, spun by the executor
  // above rather than a thread of the listener's own.
  std::shared_ptr<tf2_ros::Buffer> tf;
  std::shared_ptr<tf2_ros::TransformListener> tfListener;
  // Loaded component libraries, one loader each. Shared with the handles of
  // the nodes made from them, so a library outlives every object it made.
  std::mutex loadersMutex;
  std::map<std::string, std::shared_ptr<class_loader::ClassLoader>> loaders;
};

class Handle : public PhRosHandle {
public:
  explicit Handle(std::function<void()> release)
      : _release(std::move(release)) {}
  ~Handle() override {
    if (_release)
      _release();
  }

private:
  std::function<void()> _release;
};

// Everything a subscription needs between messages. Its callbacks share one
// mutually exclusive group, so they never run at once and need no lock: the
// camera info an image reads is written by a callback in the same group.
struct Binding {
  rclcpp::CallbackGroup::SharedPtr group;
  std::vector<rclcpp::SubscriptionBase::SharedPtr> subscriptions;
  PhRosImagePool pool;
  PhSensorIntrinsics intrinsics;
  uint64_t sequence = 0;
  std::string topic;
  std::string lastError;
  // The newest message's header.frame_id: read by the plugin's thread, so
  // the one field here behind a lock.
  mutable std::mutex frameMutex;
  std::string frameId;

  // A conversion that fails says so once, not once per message.
  void failed(const std::string &error) {
    if (error == lastError)
      return;
    lastError = error;
    log(PhRosLogLevel::Warn, topic + ": " + error);
  }

  void stampedIn(const std::string &frame) {
    std::lock_guard<std::mutex> lock(frameMutex);
    if (frameId != frame)
      frameId = frame;
  }
};

// A subscription's handle: ends it when dropped, and says where its messages
// are stamped.
class BindingHandle : public PhRosHandle {
public:
  explicit BindingHandle(std::shared_ptr<Binding> binding)
      : _binding(std::move(binding)) {}
  ~BindingHandle() override {
    // The subscriptions' callbacks hold the binding; dropping them ends the
    // cycle (see subscribeSimple).
    _binding->subscriptions.clear();
  }

  std::string frameId() const override {
    std::lock_guard<std::mutex> lock(_binding->frameMutex);
    return _binding->frameId;
  }

private:
  std::shared_ptr<Binding> _binding;
};

// A ROS transform as a matrix: rotation from the quaternion, then the
// translation.
PhMatrix4f toMatrix(const geometry_msgs::msg::Transform &t) {
  const double x = t.rotation.x, y = t.rotation.y, z = t.rotation.z,
               w = t.rotation.w;
  PhMatrix4f m = PhMatrix4f::Identity();
  m(0, 0) = static_cast<float>(1 - 2 * (y * y + z * z));
  m(0, 1) = static_cast<float>(2 * (x * y - z * w));
  m(0, 2) = static_cast<float>(2 * (x * z + y * w));
  m(1, 0) = static_cast<float>(2 * (x * y + z * w));
  m(1, 1) = static_cast<float>(1 - 2 * (x * x + z * z));
  m(1, 2) = static_cast<float>(2 * (y * z - x * w));
  m(2, 0) = static_cast<float>(2 * (x * z - y * w));
  m(2, 1) = static_cast<float>(2 * (y * z + x * w));
  m(2, 2) = static_cast<float>(1 - 2 * (x * x + y * y));
  m(0, 3) = static_cast<float>(t.translation.x);
  m(1, 3) = static_cast<float>(t.translation.y);
  m(2, 3) = static_cast<float>(t.translation.z);
  return m;
}

std::vector<std::string> split(const std::string &text, char separator) {
  std::vector<std::string> parts;
  std::istringstream in(text);
  for (std::string part; std::getline(in, part, separator);)
    if (!part.empty())
      parts.push_back(part);
  return parts;
}

class Backend : public PhRosBackend {
public:
  ~Backend() override { stop(); }

  bool start(const PhRosConfig &config, std::string &error) override {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_ros)
      return true;
    {
      std::lock_guard<std::mutex> logLock(g_logMutex);
      g_log = config.log;
    }
    int validity = 0;
    size_t invalidAt = 0;
    if (rmw_validate_node_name(config.nodeName.c_str(), &validity,
                               &invalidAt) != RMW_RET_OK ||
        validity != RMW_NODE_NAME_VALID) {
      error = "'" + config.nodeName + "' is not a valid node name";
      return false;
    }
    try {
      auto ros = std::make_shared<Ros>();
      rclcpp::InitOptions init;
      // rclcpp would route ROS's logging to the console and a log file; it
      // goes to the engine's log instead.
      init.auto_initialize_logging(false);
      if (config.domainId >= 0)
        init.set_domain_id(static_cast<size_t>(config.domainId));
      rcutils_logging_initialize();
      rcutils_logging_set_output_handler(forwardRosLog);

      ros->context = std::make_shared<rclcpp::Context>();
      ros->context->init(0, nullptr, init);

      rclcpp::NodeOptions nodeOptions;
      nodeOptions.context(ros->context);
      ros->node = std::make_shared<rclcpp::Node>(config.nodeName, nodeOptions);

      rclcpp::ExecutorOptions executorOptions;
      executorOptions.context = ros->context;
      // A few threads, so one busy node -- a camera driver converting frames
      // -- does not hold up the rest.
      ros->executor = std::make_shared<rclcpp::executors::MultiThreadedExecutor>(
          executorOptions, 4);
      ros->executor->add_node(ros->node);
      ros->tf = std::make_shared<tf2_ros::Buffer>(ros->node->get_clock());
      ros->tfListener = std::make_shared<tf2_ros::TransformListener>(
          *ros->tf,
          tf2_ros::TransformListener::RequiredInterfaces(
              ros->node->get_node_base_interface(),
              ros->node->get_node_logging_interface(),
              ros->node->get_node_parameters_interface(),
              ros->node->get_node_topics_interface()),
          /*spin_thread=*/false);
      ros->spinner = std::thread([executor = ros->executor] {
        try {
          executor->spin();
        } catch (const std::exception &e) {
          log(PhRosLogLevel::Error, std::string("executor stopped: ") + e.what());
        }
      });
      _ros = std::move(ros);
      return true;
    } catch (const std::exception &e) {
      error = e.what();
      return false;
    }
  }

  void stop() override {
    std::shared_ptr<Ros> ros;
    {
      std::lock_guard<std::mutex> lock(_mutex);
      ros = std::move(_ros);
    }
    if (!ros)
      return;
    ros->executor->cancel();
    if (ros->spinner.joinable())
      ros->spinner.join();
    ros->executor->remove_node(ros->node);
    ros->tfListener.reset();
    ros->node.reset();
    ros->context->shutdown("Phantom Studio stopped ROS");
    // Loaders still referenced by a node handle stay with that handle.
    {
      std::lock_guard<std::mutex> lock(ros->loadersMutex);
      ros->loaders.clear();
    }
    // The sink is the plugin's code, which may be unmapped next; this module
    // stays (it is pinned) and ROS may still log from a handle dropped later.
    std::lock_guard<std::mutex> logLock(g_logMutex);
    g_log = nullptr;
  }

  bool isRunning() const override {
    std::lock_guard<std::mutex> lock(_mutex);
    return _ros != nullptr;
  }

  std::vector<PhRosTopic> topics() const override {
    auto ros = current();
    std::vector<PhRosTopic> topics;
    if (!ros)
      return topics;
    try {
      for (auto &[name, types] : ros->node->get_topic_names_and_types())
        topics.push_back({name, types});
    } catch (const std::exception &e) {
      log(PhRosLogLevel::Warn, std::string("cannot list topics: ") + e.what());
    }
    return topics;
  }

  std::vector<PhRosComponentType> componentTypes() const override {
    std::vector<PhRosComponentType> types;
    for (const auto &entry : componentIndex())
      types.push_back({entry.package, entry.className});
    return types;
  }

  std::vector<std::string> tfFrames() const override {
    auto ros = current();
    return ros ? ros->tf->getAllFrameNames() : std::vector<std::string>{};
  }

  std::optional<PhMatrix4f>
  lookupTransform(const std::string &target,
                  const std::string &source) const override {
    auto ros = current();
    if (!ros || target.empty() || source.empty())
      return std::nullopt;
    // Asked first: lookupTransform reports "not yet" by throwing, and a
    // device asks several times a second while TF fills in.
    if (!ros->tf->canTransform(target, source, tf2::TimePointZero))
      return std::nullopt;
    try {
      return toMatrix(
          ros->tf->lookupTransform(target, source, tf2::TimePointZero)
              .transform);
    } catch (const tf2::TransformException &) {
      return std::nullopt;
    }
  }

  std::unique_ptr<PhRosHandle>
  loadComponent(const std::string &className,
                const std::vector<std::string> &arguments,
                std::string &error) override {
    auto ros = current();
    if (!ros) {
      error = "ROS is not running";
      return nullptr;
    }
    std::string library;
    for (const auto &entry : componentIndex())
      if (entry.className == className)
        library = entry.library;
    if (library.empty()) {
      error = "no installed package offers the component '" + className + "'";
      return nullptr;
    }
    try {
      std::shared_ptr<class_loader::ClassLoader> loader;
      {
        std::lock_guard<std::mutex> lock(ros->loadersMutex);
        auto &cached = ros->loaders[library];
        if (!cached)
          cached = std::make_shared<class_loader::ClassLoader>(library);
        loader = cached;
      }
      const std::string factoryName =
          "rclcpp_components::NodeFactoryTemplate<" + className + ">";
      auto factory =
          loader->createInstance<rclcpp_components::NodeFactory>(factoryName);

      // As a command line spells them; "--ros-args" is implied when left out,
      // since nothing else here would read the arguments.
      std::vector<std::string> args = arguments;
      if (!args.empty() &&
          std::ranges::find(args, "--ros-args") == args.end())
        args.insert(args.begin(), "--ros-args");
      rclcpp::NodeOptions options;
      options.context(ros->context);
      options.arguments(args);
      auto wrapper = std::make_shared<rclcpp_components::NodeInstanceWrapper>(
          factory->create_node_instance(options));
      auto base = wrapper->get_node_base_interface();
      ros->executor->add_node(base);
      log(PhRosLogLevel::Info, "loaded " + className + " as " +
                                   base->get_fully_qualified_name());

      std::weak_ptr<Ros> weak = ros;
      return std::make_unique<Handle>([weak, wrapper, factory, loader,
                                       className]() mutable {
        if (auto running = weak.lock()) {
          try {
            running->executor->remove_node(wrapper->get_node_base_interface());
          } catch (const std::exception &e) {
            log(PhRosLogLevel::Warn,
                "unloading " + className + ": " + e.what());
          }
        }
        // The node, then what made it, then the library they came from.
        wrapper.reset();
        factory.reset();
        loader.reset();
      });
    } catch (const std::exception &e) {
      error = "cannot load " + className + ": " + e.what();
      return nullptr;
    }
  }

  std::unique_ptr<PhRosHandle>
  subscribeCamera(const std::string &imageTopic, const std::string &infoTopic,
                  std::function<void(PhCameraFrame)> sink,
                  std::string &error) override {
    return subscribeImage<PhCameraFrame>(
        imageTopic, infoTopic, std::move(sink), error,
        [](const sensor_msgs::msg::Image &msg, Binding &b, PhCameraFrame &frame,
           std::string &why) {
          frame.image = phRosCameraImage(msg, b.pool, why);
          frame.intrinsics = b.intrinsics;
          return frame.image != nullptr;
        });
  }

  std::unique_ptr<PhRosHandle>
  subscribeDepth(const std::string &imageTopic, const std::string &infoTopic,
                 std::function<void(PhDepthFrame)> sink,
                 std::string &error) override {
    return subscribeImage<PhDepthFrame>(
        imageTopic, infoTopic, std::move(sink), error,
        [](const sensor_msgs::msg::Image &msg, Binding &b, PhDepthFrame &frame,
           std::string &why) {
          frame.depth = phRosDepthImage(msg, b.pool, why);
          frame.intrinsics = b.intrinsics;
          return frame.depth != nullptr;
        });
  }

  std::unique_ptr<PhRosHandle>
  subscribeImu(const std::string &topic, std::function<void(PhImuFrame)> sink,
               std::string &error) override {
    return subscribeSimple<sensor_msgs::msg::Imu, PhImuFrame>(
        topic, "sensor_msgs/msg/Imu", std::move(sink), error,
        [](const sensor_msgs::msg::Imu &msg, Binding &, PhImuFrame &frame,
           std::string &) {
          frame = phRosImu(msg);
          return true;
        });
  }

  std::unique_ptr<PhRosHandle>
  subscribeRange(const std::string &topic,
                 std::function<void(PhRangeFrame)> sink,
                 std::string &error) override {
    return subscribeSimple<sensor_msgs::msg::Range, PhRangeFrame>(
        topic, "sensor_msgs/msg/Range", std::move(sink), error,
        [](const sensor_msgs::msg::Range &msg, Binding &, PhRangeFrame &frame,
           std::string &) {
          frame = phRosRange(msg);
          return true;
        });
  }

  std::unique_ptr<PhRosHandle>
  subscribeScan(const std::string &topic,
                std::function<void(PhLaserScanFrame)> sink,
                std::string &error) override {
    return subscribeSimple<sensor_msgs::msg::LaserScan, PhLaserScanFrame>(
        topic, "sensor_msgs/msg/LaserScan", std::move(sink), error,
        [](const sensor_msgs::msg::LaserScan &msg, Binding &,
           PhLaserScanFrame &frame, std::string &) {
          frame = phRosScan(msg);
          return true;
        });
  }

  std::unique_ptr<PhRosHandle>
  subscribePoints(const std::string &topic,
                  std::function<void(PhPointCloudFrame)> sink,
                  std::string &error) override {
    return subscribeSimple<sensor_msgs::msg::PointCloud2, PhPointCloudFrame>(
        topic, "sensor_msgs/msg/PointCloud2", std::move(sink), error,
        [](const sensor_msgs::msg::PointCloud2 &msg, Binding &,
           PhPointCloudFrame &frame, std::string &why) {
          auto cloud = phRosPointCloud(msg, why);
          if (!cloud)
            return false;
          frame.stamp.deviceTimeNs = phRosStampNs(msg.header.stamp);
          frame.points = std::move(cloud);
          return true;
        });
  }

private:
  struct ComponentEntry {
    std::string package;
    std::string className;
    std::string library; // absolute
  };

  // The ament index's rclcpp_components resources: one line per component,
  // "class;library", the library relative to the package's prefix.
  static std::vector<ComponentEntry> componentIndex() {
    std::vector<ComponentEntry> entries;
    try {
      for (const auto &[package, prefix] :
           ament_index_cpp::get_resources("rclcpp_components")) {
        std::string content;
        if (!ament_index_cpp::get_resource("rclcpp_components", package,
                                           content))
          continue;
        for (const std::string &line : split(content, '\n')) {
          auto parts = split(line, ';');
          if (parts.size() < 2)
            continue;
          std::string library = parts[1];
          while (!library.empty() &&
                 (library.back() == '\r' || library.back() == ' '))
            library.pop_back();
          entries.push_back({package, parts[0], prefix + "/" + library});
        }
      }
    } catch (const std::exception &e) {
      log(PhRosLogLevel::Warn,
          std::string("cannot read the ament index: ") + e.what());
    }
    return entries;
  }

  std::shared_ptr<Ros> current() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _ros;
  }

  // The topic as the graph names it, after checking it can be subscribed as
  // `type`. Checked up front because rclcpp reports a clash as an exception
  // from inside the subscription's constructor, and unwinding out of that
  // takes the process down on this ROS build.
  static bool resolve(Ros &ros, const std::string &topic, const char *type,
                      std::string &resolved, std::string &error) {
    if (topic.empty()) {
      error = "no topic";
      return false;
    }
    int validity = 0;
    size_t invalidAt = 0;
    if (rcl_validate_topic_name(topic.c_str(), &validity, &invalidAt) !=
            RCL_RET_OK ||
        validity != RCL_TOPIC_NAME_VALID) {
      error = "'" + topic + "' is not a valid topic name";
      return false;
    }
    try {
      resolved =
          ros.node->get_node_topics_interface()->resolve_topic_name(topic);
      const auto graph = ros.node->get_topic_names_and_types();
      if (auto it = graph.find(resolved); it != graph.end() &&
                                          std::ranges::find(it->second, type) ==
                                              it->second.end()) {
        std::string carried;
        for (const auto &t : it->second)
          carried += (carried.empty() ? "" : ", ") + t;
        error = resolved + " carries " + carried + ", not " + type;
        return false;
      }
    } catch (const std::exception &e) {
      error = topic + ": " + e.what();
      return false;
    }
    return true;
  }

  template <typename Msg, typename Frame, typename Convert>
  std::unique_ptr<PhRosHandle>
  subscribeSimple(const std::string &topic, const char *type,
                  std::function<void(Frame)> sink, std::string &error,
                  Convert convert) {
    auto ros = current();
    if (!ros) {
      error = "ROS is not running";
      return nullptr;
    }
    std::string resolved;
    if (!resolve(*ros, topic, type, resolved, error))
      return nullptr;
    auto binding = std::make_shared<Binding>();
    binding->topic = resolved;
    try {
      binding->group = ros->node->create_callback_group(
          rclcpp::CallbackGroupType::MutuallyExclusive);
      rclcpp::SubscriptionOptions options;
      options.callback_group = binding->group;
      // Shared, not borrowed: a callback already running when the handle goes
      // finishes on a binding that is still there. The handle clears the
      // subscriptions, which ends the cycle.
      std::shared_ptr<Binding> b = binding;
      binding->subscriptions.push_back(ros->node->create_subscription<Msg>(
          resolved, rclcpp::SensorDataQoS(),
          [b, sink, convert](typename Msg::ConstSharedPtr msg) {
            Frame frame;
            std::string why;
            if (!convert(*msg, *b, frame, why)) {
              b->failed(why);
              return;
            }
            frame.stamp.sequence = ++b->sequence;
            b->stampedIn(msg->header.frame_id);
            sink(std::move(frame));
          },
          options));
    } catch (const std::exception &e) {
      error = resolved + ": " + e.what();
      return nullptr;
    }
    return std::make_unique<BindingHandle>(std::move(binding));
  }

  template <typename Frame, typename Convert>
  std::unique_ptr<PhRosHandle>
  subscribeImage(const std::string &imageTopic, const std::string &infoTopic,
                 std::function<void(Frame)> sink, std::string &error,
                 Convert convert) {
    auto ros = current();
    if (!ros) {
      error = "ROS is not running";
      return nullptr;
    }
    std::string image, info;
    if (!resolve(*ros, imageTopic, "sensor_msgs/msg/Image", image, error))
      return nullptr;
    if (!infoTopic.empty() &&
        !resolve(*ros, infoTopic, "sensor_msgs/msg/CameraInfo", info, error))
      return nullptr;
    auto binding = std::make_shared<Binding>();
    binding->topic = image;
    try {
      binding->group = ros->node->create_callback_group(
          rclcpp::CallbackGroupType::MutuallyExclusive);
      rclcpp::SubscriptionOptions options;
      options.callback_group = binding->group;
      // Shared, not borrowed: a callback already running when the handle goes
      // finishes on a binding that is still there. The handle clears the
      // subscriptions, which ends the cycle.
      std::shared_ptr<Binding> b = binding;
      if (!info.empty())
        binding->subscriptions.push_back(
            ros->node->create_subscription<sensor_msgs::msg::CameraInfo>(
                info, rclcpp::SensorDataQoS(),
                [b](sensor_msgs::msg::CameraInfo::ConstSharedPtr msg) {
                  b->intrinsics = phRosIntrinsics(*msg);
                },
                options));
      binding->subscriptions.push_back(
          ros->node->create_subscription<sensor_msgs::msg::Image>(
              image, rclcpp::SensorDataQoS(),
              [b, sink, convert](sensor_msgs::msg::Image::ConstSharedPtr msg) {
                Frame frame;
                std::string why;
                if (!convert(*msg, *b, frame, why)) {
                  b->failed(why);
                  return;
                }
                frame.stamp.sequence = ++b->sequence;
                frame.stamp.deviceTimeNs = phRosStampNs(msg->header.stamp);
                b->stampedIn(msg->header.frame_id);
                sink(std::move(frame));
              },
              options));
    } catch (const std::exception &e) {
      error = image + ": " + e.what();
      return nullptr;
    }
    return std::make_unique<BindingHandle>(std::move(binding));
  }

  mutable std::mutex _mutex;
  std::shared_ptr<Ros> _ros;
};

} // namespace

PH_ROS_BRIDGE_EXPORT PhRosBackend *phRosCreateBackend() {
  return new Backend();
}
