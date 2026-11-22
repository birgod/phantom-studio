#include "PhRosPublisherResource.hpp"

#include "core/PhFrameStamp.hpp"
#include "cv/PhOccupancyGrid.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceClaim.hpp"
#include "PhRosBackend.hpp"
#include "PhRosEncode.hpp"
#include "PhRosRuntime.hpp"

#include <cctype>
#include <chrono>
#include <condition_variable>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kBetweenLooks = std::chrono::milliseconds(5);
constexpr auto kBetweenReports = std::chrono::milliseconds(500);
constexpr auto kRetryInterval = std::chrono::seconds(1);

constexpr const char *kOccupancyType = "nav_msgs/msg/OccupancyGrid";
constexpr const char *kPointsType = "sensor_msgs/msg/PointCloud2";
constexpr const char *kPoseType = "geometry_msgs/msg/PoseStamped";
constexpr const char *kTfType = "tf2_msgs/msg/TFMessage";
constexpr const char *kDetectionsType = "vision_msgs/msg/Detection3DArray";
constexpr const char *kMarkersType = "visualization_msgs/msg/MarkerArray";

// What the thread publishes by. A change makes every topic again.
struct Config {
  std::shared_ptr<PhSensorSourceResource> source;
  std::string topicNamespace = "/phantom";
  std::string topics;
  std::string frameId = "map";
  PhRosPublishAxes axes = PhRosPublishAxes::Scene;
  std::string tfChildFrame;
};

// One sensor's topic.
struct Channel {
  std::string kind;
  std::string topic;
  std::unique_ptr<PhRosPublisher> publisher;
  std::unique_ptr<PhRosPublisher> tf;
  // Objects also go to RViz, on <topic>_markers: vision_msgs is not on every
  // robot, visualization_msgs is, and either works without the other.
  std::unique_ptr<PhRosPublisher> markers;
  std::string markersProblem;
  uint64_t seen = 0;
  std::string problem; // why it is not published; set once
};

int64_t epochNow() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string trimmed(const std::string &text) {
  const size_t first = text.find_first_not_of(" \t\r");
  if (first == std::string::npos)
    return {};
  return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

std::mutex g_publishersMutex;
std::vector<std::weak_ptr<PhRosPublisherResource::Impl>> g_publishers;

} // namespace

struct PhRosPublisherResource::Impl {
  PhRosPublisherResource *owner = nullptr;

  mutable std::mutex mutex;
  Config config;
  uint64_t configVersion = 0;
  bool publishing = false;
  PhStatus status;

  // Touched only where the resource is edited.
  PhResourceClaim<PhSensorSourceResource> claim;
  std::jthread worker;
  std::condition_variable_any wake;

  void say(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("RosPublisher");
    const int64_t epochOffset = epochNow() - PhFrameStamp::now();
    std::map<std::string, Channel> channels;
    uint64_t version = 0;
    auto lastReport = Clock::now() - kBetweenReports;
    std::unique_lock lock(mutex);
    while (!stop.stop_requested()) {
      const Config running = config;
      if (configVersion != version) {
        version = configVersion;
        channels.clear();
      }
      lock.unlock();

      std::chrono::steady_clock::duration pause = kBetweenLooks;
      PhRosBackend *ros = PhRosRuntime::acquire();
      if (!ros) {
        channels.clear();
        say(PhDiagnostic::error(PhRosRuntime::status()));
        pause = kRetryInterval;
      } else if (!running.source) {
        say(PhDiagnostic::info("Choose the asset to publish."));
        pause = kRetryInterval;
      } else {
        for (const auto &sensor : running.source->getSensors()) {
          Channel &channel = channels[sensor->name()];
          if (channel.kind != sensor->kind())
            channel = open(*ros, running, *sensor);
          publishNew(running, *sensor, channel, epochOffset);
        }
        if (Clock::now() - lastReport >= kBetweenReports) {
          lastReport = Clock::now();
          say(report(channels));
        }
      }

      lock.lock();
      wake.wait_for(lock, stop, pause,
                    [&] { return configVersion != version; });
    }
  }

  static Channel open(PhRosBackend &ros, const Config &config,
                      const PhSensor &sensor) {
    Channel channel;
    channel.kind = sensor.kind();
    channel.topic =
        topicFor(config.topicNamespace, config.topics, sensor.name());
    const char *type = nullptr;
    PhRosQos qos = PhRosQos::Default;
    if (channel.kind == PhOccupancyGridFrame::kKind) {
      type = kOccupancyType;
      qos = PhRosQos::Latched;
    } else if (channel.kind == PhPointCloudFrame::kKind) {
      type = kPointsType;
    } else if (channel.kind == PhPoseFrame::kKind) {
      type = kPoseType;
    } else if (channel.kind == PhObjectFrame::kKind) {
      type = kDetectionsType;
    } else {
      channel.problem = "no ROS message for " + channel.kind;
      return channel;
    }
    std::string error;
    if (channel.kind == PhObjectFrame::kKind) {
      channel.markers = ros.advertise(channel.topic + "_markers", kMarkersType,
                                      PhRosQos::Default, error);
      if (!channel.markers)
        channel.markersProblem = error;
    }
    channel.publisher = ros.advertise(channel.topic, type, qos, error);
    if (!channel.publisher) {
      channel.problem = error;
      return channel;
    }
    if (channel.kind == PhPoseFrame::kKind && !config.tfChildFrame.empty()) {
      channel.tf = ros.advertise("/tf", kTfType, PhRosQos::Default, error);
      if (!channel.tf)
        channel.problem = "/tf: " + error;
    }
    return channel;
  }

  static void publishNew(const Config &config, const PhSensor &sensor,
                         Channel &channel, int64_t epochOffset) {
    if (!channel.publisher && !channel.markers)
      return;
    // Read before the sample: one published between the two is sent next time
    // rather than counted as sent.
    const uint64_t count = sensor.frameCount();
    if (count == channel.seen)
      return;
    channel.seen = count;
    const bool sceneAxes = config.axes == PhRosPublishAxes::Scene;
    const auto headerOf = [&](const PhSensorStamp &stamp) {
      return PhRosHeader{stamp.hostTimeNs + epochOffset, config.frameId};
    };
    std::string error;
    const auto send = [&](PhRosPublisher &to,
                          const std::vector<std::byte> &message) {
      if (!to.publishSerialized(message, error))
        (&to == channel.markers.get() ? channel.markersProblem
                                      : channel.problem) = error;
    };
    if (channel.kind == PhOccupancyGridFrame::kKind) {
      const auto &grid = static_cast<const PhOccupancyGridSensor &>(sensor);
      if (auto frame = grid.latest(); frame && !frame->cells.empty())
        send(*channel.publisher,
             PhRosEncode::occupancyGrid(*frame, headerOf(frame->stamp)));
    } else if (channel.kind == PhPointCloudFrame::kKind) {
      const auto &points = static_cast<const PhPointCloudSensor &>(sensor);
      if (auto frame = points.latest(); frame && frame->points)
        send(*channel.publisher,
             PhRosEncode::pointCloud(*frame->points, headerOf(frame->stamp),
                                     sceneAxes));
    } else if (channel.kind == PhPoseFrame::kKind) {
      const auto &pose = static_cast<const PhPoseSensor &>(sensor);
      if (auto frame = pose.latest()) {
        const PhRosHeader header = headerOf(frame->stamp);
        send(*channel.publisher,
             PhRosEncode::poseStamped(*frame, header, sceneAxes));
        if (channel.tf)
          send(*channel.tf,
               PhRosEncode::transform(*frame, header, config.tfChildFrame,
                                      sceneAxes));
      }
    } else if (channel.kind == PhObjectFrame::kKind) {
      const auto &objects = static_cast<const PhObjectSensor &>(sensor);
      if (auto frame = objects.latest()) {
        const PhRosHeader header = headerOf(frame->stamp);
        if (channel.publisher)
          send(*channel.publisher, PhRosEncode::detections(*frame, header));
        if (channel.markers)
          send(*channel.markers, PhRosEncode::markers(*frame, header));
      }
    }
  }

  static PhDiagnostic report(const std::map<std::string, Channel> &channels) {
    std::vector<std::string> sent, left, failed;
    for (const auto &[name, channel] : channels) {
      if (channel.markers && channel.markersProblem.empty())
        sent.push_back(channel.topic + "_markers");
      else if (!channel.markersProblem.empty())
        failed.push_back(channel.topic + "_markers: " + channel.markersProblem);
      if (channel.publisher && channel.problem.empty())
        sent.push_back(channel.topic);
      else if (channel.publisher)
        failed.push_back(channel.topic + ": " + channel.problem);
      else if (channel.problem.starts_with("no ROS message"))
        left.push_back(name + " (" + channel.kind + ")");
      else
        failed.push_back(channel.topic + ": " + channel.problem);
    }
    const auto joined = [](const std::vector<std::string> &items) {
      std::string text;
      for (const std::string &item : items)
        text += (text.empty() ? "" : ", ") + item;
      return text;
    };
    std::string text = sent.empty() ? std::string("Nothing to publish.")
                                    : "Publishing " + joined(sent) + ".";
    if (!left.empty())
      text += " Not published: " + joined(left) + ".";
    if (!failed.empty())
      return PhDiagnostic::warning(text + " Failed: " + joined(failed) + ".");
    return sent.empty() ? PhDiagnostic::info(text) : PhDiagnostic::ok(text);
  }
};

PhRosPublisherResource::PhRosPublisherResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->status.setOwner(this);
  _impl->status.info("Choose the asset to publish, then publish.");
  std::lock_guard lock(g_publishersMutex);
  std::erase_if(g_publishers, [](const auto &weak) { return weak.expired(); });
  g_publishers.push_back(_impl);
}

PhRosPublisherResource::~PhRosPublisherResource() { stopPublishing(); }

PhRef<PhSensorSourceResource> PhRosPublisherResource::getSource() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->config.source;
}

void PhRosPublisherResource::setSource(PhRef<PhSensorSourceResource> source) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->config.source == source.shared())
      return;
    _impl->config.source = source.shared();
    ++_impl->configVersion;
  }
  _impl->wake.notify_all();
  _impl->claim.set(source.shared());
  notifyPropertyChanged("source");
}

bool PhRosPublisherResource::isPublishing() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->publishing;
}

void PhRosPublisherResource::setPublishing(bool publishing) {
  publishing ? startPublishing() : stopPublishing();
}

void PhRosPublisherResource::startPublishing() {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->publishing)
      return;
    _impl->publishing = true;
  }
  _impl->claim = PhResourceClaim<PhSensorSourceResource>(getSource().shared());
  _impl->claim.setActive(true);
  _impl->worker = std::jthread(
      [impl = _impl](std::stop_token stop) { impl->run(std::move(stop)); });
  notifyPropertyChanged("publishing");
}

void PhRosPublisherResource::stopPublishing() {
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->publishing)
      return;
    _impl->publishing = false;
  }
  _impl->worker = {}; // asks it to stop and joins
  _impl->claim.setActive(false);
  _impl->claim = {};
  _impl->status.info("Not publishing.");
  notifyPropertyChanged("publishing");
}

#define PH_ROS_PUBLISHER_TEXT(getter, setter, field, name)                     \
  std::string PhRosPublisherResource::getter() const {                         \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->config.field;                                                \
  }                                                                            \
  void PhRosPublisherResource::setter(const std::string &value) {              \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->config.field == value)                                        \
        return;                                                                \
      _impl->config.field = value;                                             \
      ++_impl->configVersion;                                                  \
    }                                                                          \
    _impl->wake.notify_all();                                                  \
    notifyPropertyChanged(name);                                               \
  }

PH_ROS_PUBLISHER_TEXT(getTopicNamespace, setTopicNamespace, topicNamespace,
                      "topicNamespace")
PH_ROS_PUBLISHER_TEXT(getTopics, setTopics, topics, "topics")
PH_ROS_PUBLISHER_TEXT(getFrameId, setFrameId, frameId, "frameId")
PH_ROS_PUBLISHER_TEXT(getTfChildFrame, setTfChildFrame, tfChildFrame,
                      "tfChildFrame")
#undef PH_ROS_PUBLISHER_TEXT

PhRosPublishAxes PhRosPublisherResource::getAxes() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->config.axes;
}

void PhRosPublisherResource::setAxes(PhRosPublishAxes axes) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->config.axes == axes)
      return;
    _impl->config.axes = axes;
    ++_impl->configVersion;
  }
  _impl->wake.notify_all();
  notifyPropertyChanged("axes");
}

PhDiagnostic PhRosPublisherResource::getStatus() const {
  return _impl->status.get();
}

std::string PhRosPublisherResource::topicFor(const std::string &topicNamespace,
                                             const std::string &topics,
                                             const std::string &sensor) {
  std::istringstream lines(topics);
  for (std::string line; std::getline(lines, line);) {
    line = trimmed(line);
    if (line.empty() || line.front() == '#')
      continue;
    // The sensor's name may have spaces; the topic is the last word.
    const size_t space = line.find_last_of(" \t");
    if (space != std::string::npos && trimmed(line.substr(0, space)) == sensor)
      return trimmed(line.substr(space + 1));
  }
  std::string name;
  for (const char c : sensor) {
    const auto u = static_cast<unsigned char>(c);
    name += std::isalnum(u) ? static_cast<char>(std::tolower(u)) : '_';
  }
  std::string prefix = trimmed(topicNamespace);
  while (!prefix.empty() && prefix.back() == '/')
    prefix.pop_back();
  return prefix + "/" + name;
}

void PhRosPublisherResource::stopAll() {
  std::vector<std::shared_ptr<Impl>> live;
  {
    std::lock_guard lock(g_publishersMutex);
    for (const auto &weak : g_publishers)
      if (auto impl = weak.lock())
        live.push_back(std::move(impl));
  }
  for (const auto &impl : live)
    if (impl->owner)
      impl->owner->stopPublishing();
}

PH_REGISTRATION {
  PhEnum<PhRosPublishAxes>("RosPublishAxes")
      .module("ROS")
      .value("Scene", PhRosPublishAxes::Scene)
      .value("Sensor", PhRosPublishAxes::Sensor);

  using R = PhRosPublisherResource;
  PhType<R>("RosPublisherResource")
      .module("ROS")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "broadcast")
      .type_meta("label", std::string("ROS Publisher"))
      .property("source", &R::getSource, &R::setSource)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The asset whose sensors go to ROS: a SLAM, a depth camera, a "
            "tracker, a change detector. Occupancy grids, point clouds, poses "
            "and objects (vision_msgs Detection3DArray, and a MarkerArray on "
            "<topic>_markers for RViz) are sent. It runs while publishing, "
            "whether or not anything else uses it.")
      .property("publishing", &R::isPublishing, &R::setPublishing)
      .meta(PhMeta::Description,
            "On sends the sensors as topics. Kept with the asset: a project "
            "opened with it on publishes straight away, as a robot's does.")
      .method("startPublishing", &R::startPublishing)
      .meta(PhMeta::AssetAction, "Publish")
      .method("stopPublishing", &R::stopPublishing)
      .meta(PhMeta::AssetAction, "Stop Publishing")
      .property("topicNamespace", &R::getTopicNamespace, &R::setTopicNamespace)
      .meta(PhMeta::Description,
            "Where the topics go: the sensor \"Occupancy\" on "
            "<namespace>/occupancy.")
      .property("topics", &R::getTopics, &R::setTopics)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "A sensor's own topic, one per line: \"Occupancy /map\" for a "
            "planner that reads /map. Lines starting with # are skipped.")
      .property("frameId", &R::getFrameId, &R::setFrameId)
      .meta(PhMeta::Description,
            "The TF frame the messages are in: \"map\" for a SLAM's, the "
            "sensor's frame for a device's.")
      .property("axes", &R::getAxes, &R::setAxes)
      .meta(PhMeta::Description,
            "Scene: positions are in a scene's axes (a SLAM map and pose) and "
            "are turned to ROS's (x forward, y left, z up). Sensor: they are "
            "in the sensor's own frame and go as they are. An occupancy grid "
            "is always turned.")
      .property("tfChildFrame", &R::getTfChildFrame, &R::setTfChildFrame)
      .meta(PhMeta::Description,
            "With a pose: also sent on /tf as this frame in frameId "
            "(\"camera_link\" in \"map\"). Empty sends no TF.")
      .readonly_property("status", &R::getStatus)
      .meta(PhMeta::Transient, true);
}
