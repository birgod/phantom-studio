#include "PhOusterLidarResource.hpp"
#include "PhRange.hpp"
#include <PhFilePath.hpp>
#include <PhLog.hpp>
#include <PhPointCloud.hpp>
#include <PhReflection.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <thread>

#include <ouster/core/lidar_frame.h>
#include <ouster/core/packet.h>
#include <ouster/core/sensor_config.h>
#include <ouster/core/sensor_info.h>
#include <ouster/core/xyzlut.h>
#include <ouster/pcap/pcap_packet_source.h>
#include <ouster/sensor/sensor_packet_source.h>

namespace os = ouster::sdk;

namespace {

// The SDK carries its own, older spdlog, compiled into its static libraries
// under the same names as the engine's. PH_LOG_* would instantiate the
// engine's spdlog templates in this module, and the linker would keep one
// definition of each between the two -- formatting a message threw bad_alloc.
// So this module formats with std::format and hands the line to the engine's
// exported logAt, instantiating no spdlog code at all.
template <typename... Args>
void ousterLog(spdlog::level::level_enum level, const char *file, int line,
               std::format_string<Args...> format, Args &&...args) {
  PhLog::logAt(level, file, line,
               std::format(format, std::forward<Args>(args)...));
}

#define OUSTER_LOG_INFO(...)                                                   \
  ousterLog(spdlog::level::info, __FILE__, __LINE__, __VA_ARGS__)
#define OUSTER_LOG_WARN(...)                                                   \
  ousterLog(spdlog::level::warn, __FILE__, __LINE__, __VA_ARGS__)

using Clock = std::chrono::steady_clock;

// How long one pump of packets runs before the driver thread looks at its
// settings again: the bound on how long a settings change waits to apply.
constexpr auto kPollTimeout = std::chrono::milliseconds(100);
// How long a driver that would not start waits before it is tried again. A
// sensor that will not answer is asked less often: every attempt is an HTTP
// conversation, and configuring it reinitialises it.
constexpr auto kRetryCapture = std::chrono::seconds(1);
constexpr auto kRetryNetwork = std::chrono::seconds(5);
// A sensor silent for this long is not streaming. Nothing is reconnected: the
// sockets stay open, and it streams again as soon as it is back.
constexpr auto kSilence = std::chrono::seconds(2);
// HTTP to the sensor while starting: also how long a stop can wait for it.
constexpr float kConfigTimeout = 10.0f;
// IMU samples kept on the sensor: a second at 100 Hz and then some.
constexpr size_t kImuHistory = 512;
// Ouster ranges are in millimetres.
constexpr float kRangeUnit = 0.001f;

// Columns per revolution x revolutions per second, as the sensor names them.
constexpr const char *kLidarModes[] = {"512x10",  "512x20",  "1024x10",
                                       "1024x20", "2048x10", "4096x5"};

// What a driver is started with. A change restarts it.
struct Config {
  PhOusterInput input = PhOusterInput::Network;
  std::string hostname;
  bool configureSensor = true;
  std::string lidarMode;
  int lidarPort = 7502;
  int imuPort = 7503;
  std::string metadataPath;
  std::string capturePath;
  bool captureRepeat = true;
  float captureRate = 1.0f;

  bool operator==(const Config &) const = default;
};

// What a running driver reads for every revolution.
struct Live {
  std::atomic<float> minDistance{0.0f};
  std::atomic<float> maxDistance{0.0f};
  std::atomic<int> intensity{static_cast<int>(PhOusterIntensity::Reflectivity)};
};

struct Sensors {
  std::shared_ptr<PhPointCloudSensor> points;
  std::shared_ptr<PhImuSensor> imu;
};

// "where the packets come from", for the log.
std::string sourceOf(const Config &config) {
  if (config.input == PhOusterInput::Capture)
    return config.capturePath;
  return config.hostname;
}

// A path field's value as a file: project:// and the other virtual roots, as
// every path field takes.
std::string resolvedFile(const std::string &path) {
  return PhFilePath::toUtf8(PhFilePath::resolve(path));
}

bool isFile(const std::string &path) {
  std::error_code error;
  return std::filesystem::is_regular_file(PhFilePath::fromUtf8(path), error);
}

const char *fieldOf(PhOusterIntensity intensity) {
  switch (intensity) {
  case PhOusterIntensity::Signal:
    return os::core::ChanField::SIGNAL;
  case PhOusterIntensity::NearInfrared:
    return os::core::ChanField::NEAR_IR;
  case PhOusterIntensity::Reflectivity:
  default:
    return os::core::ChanField::REFLECTIVITY;
  }
}

// One of a frame's images as floats, whatever width the profile gives it.
// Empty when the profile has no such field.
std::vector<float> imageOf(const os::core::LidarFrame &frame,
                           const std::string &name) {
  std::vector<float> values;
  if (!frame.has_field(name))
    return values;
  auto copy = [&](const auto &image) {
    values.resize(static_cast<size_t>(image.size()));
    const auto *data = image.data();
    for (size_t i = 0; i < values.size(); ++i)
      values[i] = static_cast<float>(data[i]);
  };
  switch (frame.field(name).tag()) {
  case os::core::ChanFieldType::UINT8:
    copy(frame.field<uint8_t>(name));
    break;
  case os::core::ChanFieldType::UINT16:
    copy(frame.field<uint16_t>(name));
    break;
  case os::core::ChanFieldType::UINT32:
    copy(frame.field<uint32_t>(name));
    break;
  default:
    break;
  }
  return values;
}

// A running driver: the packet source, the batcher that turns its packets into
// revolutions, and the turn from those into what the sensors publish. Made,
// pumped and destroyed on the driver thread -- the SDK runs no thread of its
// own here.
class Session {
public:
  // Null when it cannot start; `why` then says so, for the caller to log once
  // rather than once per retry.
  static std::unique_ptr<Session> start(const Config &config,
                                        const Sensors &sensors,
                                        const Live &live, std::string &why) {
    auto session = std::unique_ptr<Session>(new Session(config, sensors, live));
    try {
      if (!session->open(why))
        return nullptr;
    } catch (const std::exception &e) {
      why = sourceOf(config) + ": " + e.what();
      return nullptr;
    }
    return session;
  }

  const os::core::SensorInfo &info() const { return *_info; }

  // Packets for up to `timeout`. False when the source has failed and wants
  // starting again.
  bool pump(std::chrono::milliseconds timeout) {
    const auto deadline = Clock::now() + timeout;
    return _sensor ? pumpSensor(deadline) : pumpCapture(deadline);
  }

  // When the last revolution or IMU sample arrived; the epoch before any did.
  Clock::time_point lastData() const { return _lastData; }

  // A capture played to its end, not to be played again.
  bool finished() const { return _finished; }

private:
  Session(const Config &config, const Sensors &sensors, const Live &live)
      : _config(config), _sensors(sensors), _live(live) {}

  bool open(std::string &why) {
    std::optional<os::core::SensorInfo> metadata;
    if (!_config.metadataPath.empty()) {
      const std::string file = resolvedFile(_config.metadataPath);
      if (!isFile(file)) {
        why = _config.metadataPath + " does not exist";
        return false;
      }
      metadata = os::core::metadata_from_json(file);
    }

    if (_config.input == PhOusterInput::Capture) {
      if (_config.capturePath.empty()) {
        why = "no capture file chosen";
        return false;
      }
      const std::string file = resolvedFile(_config.capturePath);
      if (!isFile(file)) {
        why = _config.capturePath + " does not exist";
        return false;
      }
      _capture = std::make_unique<os::pcap::PcapPacketSource>(
          file, [&](os::pcap::PcapPacketSourceOptions &options) {
            // Without one named, the SDK looks beside the capture.
            if (metadata)
              options.sensor_info =
                  std::vector<os::core::SensorInfo>{*metadata};
          });
      if (_capture->sensor_info().empty()) {
        why = _config.capturePath + " has no metadata beside it";
        return false;
      }
      _info = _capture->sensor_info().front();
    } else {
      if (_config.hostname.empty()) {
        why = "no sensor hostname set";
        return false;
      }
      os::core::SensorConfig desired;
      if (!_config.lidarMode.empty())
        desired.lidar_mode = os::core::lidar_mode_of_string(_config.lidarMode);
      // Given metadata, the SDK opens the ports it names: the ones asked for
      // here win.
      if (metadata) {
        metadata->config.udp_port_lidar =
            static_cast<uint16_t>(_config.lidarPort);
        metadata->config.udp_port_imu = static_cast<uint16_t>(_config.imuPort);
      }
      const bool configure = _config.configureSensor && !metadata;
      _sensor = std::make_unique<os::sensor::SensorPacketSource>(
          _config.hostname, [&](os::sensor::SensorPacketSourceOptions &o) {
            o.lidar_port = static_cast<uint16_t>(_config.lidarPort);
            o.imu_port = static_cast<uint16_t>(_config.imuPort);
            o.config_timeout = kConfigTimeout;
            if (configure) {
              o.sensor_config = std::vector<os::core::SensorConfig>{desired};
            } else {
              o.do_not_reinitialize = true;
              o.no_auto_udp_dest = true;
            }
            if (metadata)
              o.sensor_info = std::vector<os::core::SensorInfo>{*metadata};
          });
      if (_sensor->sensor_info().empty()) {
        why = _config.hostname + " gave no metadata";
        return false;
      }
      _info = _sensor->sensor_info().front();
    }

    _batcher = std::make_unique<os::core::FrameBatcher>(_info);
    _frame = std::make_unique<os::core::LidarFrame>(_info);
    _lut.emplace(*_info, /*use_extrinsics=*/false);
    return true;
  }

  bool pumpSensor(Clock::time_point deadline) {
    for (;;) {
      const auto left = std::chrono::duration<double>(deadline - Clock::now());
      if (left.count() <= 0.0)
        return true;
      os::sensor::ClientEvent event = _sensor->get_packet(left.count());
      switch (event.type) {
      case os::sensor::ClientEvent::PACKET:
        handle(event.packet());
        break;
      case os::sensor::ClientEvent::POLL_TIMEOUT:
        break; // or a spurious wakeup: the deadline decides
      case os::sensor::ClientEvent::ERR:
      case os::sensor::ClientEvent::EXIT:
      default:
        return false;
      }
    }
  }

  // At the pace the packets were recorded at (times `captureRate`): the SDK
  // reads a file as fast as it can.
  bool pumpCapture(Clock::time_point deadline) {
    if (_finished) {
      std::this_thread::sleep_until(deadline);
      return true;
    }
    for (;;) {
      if (!_next) {
        if (!_iterator) {
          _iterator.emplace(_capture->begin());
          _paceStart.reset();
        }
        if (*_iterator == _capture->end()) {
          if (!_config.captureRepeat) {
            OUSTER_LOG_INFO("ouster: {} played to the end",
                            _config.capturePath);
            _finished = true;
            return true;
          }
          // Again from the start: nothing half-batched carries over.
          _iterator.reset();
          _batcher->reset();
          continue;
        }
        _next = (**_iterator).second;
        ++*_iterator;
      }
      const uint64_t recorded = _next->host_timestamp;
      if (!_paceStart || recorded < _paceStart->second) {
        _paceStart.emplace(Clock::now(), recorded);
      } else {
        const double rate = std::max(0.01f, _config.captureRate);
        const auto due = _paceStart->first +
                         std::chrono::duration_cast<Clock::duration>(
                             std::chrono::nanoseconds(static_cast<int64_t>(
                                 (recorded - _paceStart->second) / rate)));
        if (due > deadline) {
          std::this_thread::sleep_until(deadline);
          return true;
        }
        std::this_thread::sleep_until(due);
      }
      handle(*_next);
      _next.reset();
    }
  }

  void handle(const os::core::Packet &packet) {
    switch (packet.type()) {
    case os::core::PacketType::Lidar:
      if (_batcher->batch(packet, *_frame))
        publish(*_frame);
      break;
    case os::core::PacketType::Imu:
      if (_sensors.imu)
        publishImu(packet.as<os::core::ImuPacket>());
      break;
    default:
      break; // zone monitoring and the like
    }
  }

  void publish(const os::core::LidarFrame &frame) {
    const auto range = frame.field<uint32_t>(os::core::ChanField::RANGE);
    const auto intensityKind =
        static_cast<PhOusterIntensity>(_live.intensity.load());
    const std::vector<float> intensity = imageOf(frame, fieldOf(intensityKind));
    const float minRange = _live.minDistance.load();
    const float maxRange = _live.maxDistance.load();
    const uint32_t minRaw = static_cast<uint32_t>(minRange / kRangeUnit);
    const uint32_t maxRaw = maxRange > 0.0f
                                ? static_cast<uint32_t>(maxRange / kRangeUnit)
                                : std::numeric_limits<uint32_t>::max();

    const size_t count = static_cast<size_t>(range.size());
    const uint32_t *ranges = range.data();
    const float *direction = _lut->direction.data();
    const float *offset = _lut->offset.data();
    PhByteArray bytes(count * sizeof(PhPointCloud::PackedPoint));
    uint8_t *out = bytes.data();
    uint32_t kept = 0;
    for (size_t i = 0; i < count; ++i) {
      const uint32_t r = ranges[i];
      if (r == 0 || r < minRaw || r > maxRaw)
        continue;
      PhPointCloud::PackedPoint point;
      point.position = PhVector3f(r * direction[i * 3] + offset[i * 3],
                                  r * direction[i * 3 + 1] + offset[i * 3 + 1],
                                  r * direction[i * 3 + 2] + offset[i * 3 + 2]);
      point.intensity = i < intensity.size() ? intensity[i] : 0.0f;
      std::memcpy(out + kept * sizeof(point), &point, sizeof(point));
      ++kept;
    }
    auto points = std::make_shared<PhPointCloud>();
    points->setPackedPoints(std::move(bytes), kept);
    points->setFrameId("os_sensor");

    PhPointCloudFrame sample;
    sample.stamp.sequence = static_cast<uint64_t>(frame.frame_id);
    // The first column the sensor measured: the sensor's own clock.
    const auto status = frame.status();
    const auto times = frame.timestamp();
    for (Eigen::Index c = 0; c < status.size(); ++c)
      if (status(c) & 0x01) {
        sample.stamp.deviceTimeNs = static_cast<int64_t>(times(c));
        break;
      }
    points->setTimestampNs(static_cast<uint64_t>(sample.stamp.deviceTimeNs));
    sample.points = std::move(points);
    sample.minRange = minRange;
    sample.maxRange = maxRange;
    _sensors.points->publish(std::move(sample));
    _lastData = Clock::now();
  }

  // Both IMU profiles: the SDK reads either into m/s^2 and rad/s, one row per
  // measurement (one in the legacy packet, several in the newer one).
  void publishImu(const os::core::ImuPacket &packet) {
    const auto accel = packet.accel();
    const auto gyro = packet.gyro();
    const auto status = packet.status();
    const Eigen::Index rows = std::min(accel.rows(), gyro.rows());
    for (Eigen::Index i = 0; i < rows; ++i) {
      if (i < status.size() && !(status(i) & 0x01))
        continue;
      PhImuFrame frame;
      frame.accel = PhVector3f(accel(i, 0), accel(i, 1), accel(i, 2));
      frame.gyro = PhVector3f(gyro(i, 0), gyro(i, 1), gyro(i, 2));
      frame.hasAccel = true;
      frame.hasGyro = true;
      if (_info->format.udp_profile_imu == os::core::UDPProfileIMU::LEGACY)
        frame.stamp.deviceTimeNs = static_cast<int64_t>(packet.accel_ts());
      _sensors.imu->publish(std::move(frame));
    }
    _lastData = Clock::now();
  }

  const Config _config;
  const Sensors _sensors;
  const Live &_live;

  std::shared_ptr<os::core::SensorInfo> _info;
  std::unique_ptr<os::sensor::SensorPacketSource> _sensor;
  std::unique_ptr<os::pcap::PcapPacketSource> _capture;
  std::unique_ptr<os::core::FrameBatcher> _batcher;
  std::unique_ptr<os::core::LidarFrame> _frame;
  std::optional<os::core::XYZLutT<float>> _lut;

  // Capture playback: where in the file, the packet waiting for its time, and
  // which recorded instant the wall clock was lined up with.
  std::optional<os::core::PacketIterator> _iterator;
  std::shared_ptr<os::core::Packet> _next;
  std::optional<std::pair<Clock::time_point, uint64_t>> _paceStart;
  bool _finished = false;

  Clock::time_point _lastData{};
};

} // namespace

struct PhOusterLidarResource::Impl {
  PhOusterLidarResource *owner = nullptr;

  mutable std::mutex mutex;
  Config config;
  uint64_t configRevision = 0;
  Sensors sensors;
  bool imu = true;
  Live live;
  std::string serialNumber;
  std::string productLine;
  std::string firmware;

  std::condition_variable_any wake;
  std::jthread driver;

  template <typename T> T get(T Config::*field) const {
    std::lock_guard<std::mutex> lock(mutex);
    return config.*field;
  }

  // False when nothing changed, so a setter only restarts on a real edit.
  template <typename T> bool assign(T Config::*field, T value) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (config.*field == value)
        return false;
      config.*field = std::move(value);
      ++configRevision;
    }
    wake.notify_all();
    return true;
  }

  void startDriver() {
    if (driver.joinable())
      return;
    driver = std::jthread([this](std::stop_token stop) { run(stop); });
  }

  void stopDriver() {
    if (!driver.joinable())
      return;
    driver.request_stop();
    wake.notify_all();
    driver.join();
    driver = {};
  }

  // The driver thread: (re)start the source when the config changes or it
  // fails, pump its packets in between, and say whether the sensor is heard.
  void run(std::stop_token stop) {
    std::unique_ptr<Session> session;
    uint64_t runningRevision = 0;
    bool failing = false;
    std::string failure;
    bool streaming = false;
    bool silenceReported = false;
    auto nextAttempt = Clock::time_point{};
    auto startedAt = Clock::now();

    auto wait = [&](std::chrono::milliseconds duration) {
      std::unique_lock<std::mutex> lock(mutex);
      wake.wait_for(lock, stop, duration, [] { return false; });
    };
    auto setStreaming = [&](bool now) {
      if (streaming == now)
        return;
      streaming = now;
      owner->setStreaming(now);
    };

    while (!stop.stop_requested()) {
      Config config;
      Sensors current;
      uint64_t revision;
      {
        std::lock_guard<std::mutex> lock(mutex);
        config = this->config;
        current = sensors;
        revision = configRevision;
      }

      // An edit is tried at once, even while waiting out a failure.
      if (revision != runningRevision) {
        session.reset();
        setStreaming(false);
        nextAttempt = {};
      }

      if (!session) {
        if (Clock::now() < nextAttempt) {
          wait(kPollTimeout);
          continue;
        }
        std::string why;
        session = Session::start(config, current, live, why);
        runningRevision = revision;
        if (!session) {
          // Once per reason: a sensor that stays away says so once, and a
          // different failure after it is news again.
          if (!failing || why != failure)
            OUSTER_LOG_WARN("ouster: {} -- retrying", why);
          failing = true;
          failure = why;
          nextAttempt = Clock::now() + (config.input == PhOusterInput::Capture
                                            ? kRetryCapture
                                            : kRetryNetwork);
          continue;
        }
        const os::core::SensorInfo &info = session->info();
        OUSTER_LOG_INFO("ouster: {} is a {} ({}, {}x{})", sourceOf(config),
                        info.prod_line, info.sn, info.format.columns_per_frame,
                        info.format.pixels_per_column);
        {
          std::lock_guard<std::mutex> lock(mutex);
          serialNumber = std::to_string(info.sn);
          productLine = info.prod_line;
          firmware = info.image_rev;
        }
        failing = false;
        silenceReported = false;
        startedAt = Clock::now();
      }

      bool healthy = true;
      try {
        healthy = session->pump(kPollTimeout);
      } catch (const std::exception &e) {
        OUSTER_LOG_WARN("ouster: {}: {}", sourceOf(config), e.what());
        healthy = false;
      }
      if (!healthy) {
        session.reset();
        setStreaming(false);
        nextAttempt = Clock::now() + kRetryCapture;
        continue;
      }

      const auto last = session->lastData();
      const bool heard =
          last != Clock::time_point{} && Clock::now() - last < kSilence;
      setStreaming(heard);
      if (heard) {
        silenceReported = false;
      } else if (!silenceReported && !session->finished() &&
                 Clock::now() - startedAt > kSilence) {
        OUSTER_LOG_WARN(
            "ouster: nothing from {} on port {} yet -- is it sending "
            "here?",
            sourceOf(config), config.lidarPort);
        silenceReported = true;
      }
    }
    session.reset();
    setStreaming(false);
  }
};

namespace {

// Every resource whose driver may be running, for stopAll().
std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhOusterLidarResource::Impl>> g_live;

} // namespace

PhOusterLidarResource::PhOusterLidarResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  declareSensors();
  std::lock_guard<std::mutex> lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhOusterLidarResource::~PhOusterLidarResource() { _impl->stopDriver(); }

void PhOusterLidarResource::stopAll() {
  std::vector<std::shared_ptr<Impl>> live;
  {
    std::lock_guard<std::mutex> lock(g_liveMutex);
    for (const auto &weak : g_live)
      if (auto impl = weak.lock())
        live.push_back(std::move(impl));
  }
  for (auto &impl : live)
    impl->stopDriver();
}

void PhOusterLidarResource::onEnable() { _impl->startDriver(); }

void PhOusterLidarResource::onDisable() { _impl->stopDriver(); }

void PhOusterLidarResource::declareSensors() {
  Sensors sensors;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    // Kept across a redeclaration, so a consumer holding one keeps receiving
    // from it.
    const Sensors &old = _impl->sensors;
    sensors.points = old.points
                         ? old.points
                         : std::make_shared<PhPointCloudSensor>("Points");
    if (_impl->imu)
      sensors.imu =
          old.imu ? old.imu : std::make_shared<PhImuSensor>("IMU", kImuHistory);
    _impl->sensors = sensors;
    // The sensor's own frame is the device's, turned into its optical
    // convention; the SDK already reports the IMU in it.
    ++_impl->configRevision;
  }
  _impl->wake.notify_all();
  sensors.points->setToDevice(phSensorScannerToOptical());
  std::vector<std::shared_ptr<PhSensor>> declared{sensors.points};
  if (sensors.imu) {
    sensors.imu->setToDevice(phSensorScannerToOptical());
    declared.push_back(sensors.imu);
  }
  setSensors(std::move(declared));
}

void PhOusterLidarResource::configured(const char *property, bool redeclare) {
  if (redeclare)
    declareSensors();
  notifyPropertyChanged(property);
}

PhOusterInput PhOusterLidarResource::getInput() const {
  return _impl->get(&Config::input);
}

void PhOusterLidarResource::setInput(PhOusterInput input) {
  if (_impl->assign(&Config::input, input))
    configured("input", false);
}

const std::string &PhOusterLidarResource::getHostname() const {
  return _impl->config.hostname;
}

void PhOusterLidarResource::setHostname(const std::string &hostname) {
  if (_impl->assign(&Config::hostname, hostname))
    configured("hostname", false);
}

bool PhOusterLidarResource::getConfigureSensor() const {
  return _impl->get(&Config::configureSensor);
}

void PhOusterLidarResource::setConfigureSensor(bool configure) {
  if (_impl->assign(&Config::configureSensor, configure))
    configured("configureSensor", false);
}

const std::string &PhOusterLidarResource::getLidarMode() const {
  return _impl->config.lidarMode;
}

void PhOusterLidarResource::setLidarMode(const std::string &mode) {
  // The SDK's parser takes any "WxH"; the sensors have these.
  if (!mode.empty() &&
      std::ranges::find(kLidarModes, mode) == std::end(kLidarModes)) {
    OUSTER_LOG_WARN("ouster: '{}' is not a lidar mode", mode);
    return;
  }
  if (_impl->assign(&Config::lidarMode, mode))
    configured("lidarMode", false);
}

std::string PhOusterLidarResource::lidarModeChoices() const {
  std::string list = "\tAs the sensor is set";
  for (const char *mode : kLidarModes) {
    const std::string name = mode;
    const auto x = name.find('x');
    list += "\n" + name + "\t" + name.substr(0, x) + " columns, " +
            name.substr(x + 1) + " Hz";
  }
  return list;
}

int PhOusterLidarResource::getLidarPort() const {
  return _impl->get(&Config::lidarPort);
}

void PhOusterLidarResource::setLidarPort(int port) {
  if (_impl->assign(&Config::lidarPort, std::clamp(port, 1, 65535)))
    configured("lidarPort", false);
}

int PhOusterLidarResource::getImuPort() const {
  return _impl->get(&Config::imuPort);
}

void PhOusterLidarResource::setImuPort(int port) {
  if (_impl->assign(&Config::imuPort, std::clamp(port, 1, 65535)))
    configured("imuPort", false);
}

const std::string &PhOusterLidarResource::getMetadataPath() const {
  return _impl->config.metadataPath;
}

void PhOusterLidarResource::setMetadataPath(const std::string &path) {
  if (_impl->assign(&Config::metadataPath, path))
    configured("metadataPath", false);
}

const std::string &PhOusterLidarResource::getCapturePath() const {
  return _impl->config.capturePath;
}

void PhOusterLidarResource::setCapturePath(const std::string &path) {
  if (_impl->assign(&Config::capturePath, path))
    configured("capturePath", false);
}

bool PhOusterLidarResource::getCaptureRepeat() const {
  return _impl->get(&Config::captureRepeat);
}

void PhOusterLidarResource::setCaptureRepeat(bool repeat) {
  if (_impl->assign(&Config::captureRepeat, repeat))
    configured("captureRepeat", false);
}

float PhOusterLidarResource::getCaptureRate() const {
  return _impl->get(&Config::captureRate);
}

void PhOusterLidarResource::setCaptureRate(float rate) {
  if (_impl->assign(&Config::captureRate, std::clamp(rate, 0.01f, 100.0f)))
    configured("captureRate", false);
}

bool PhOusterLidarResource::getImu() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->imu;
}

void PhOusterLidarResource::setImu(bool enabled) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->imu == enabled)
      return;
    _impl->imu = enabled;
  }
  configured("imu", true);
}

float PhOusterLidarResource::getMinDistance() const {
  return _impl->live.minDistance.load();
}

void PhOusterLidarResource::setMinDistance(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->live.minDistance.exchange(metres) != metres)
    notifyPropertyChanged("minDistance");
}

float PhOusterLidarResource::getMaxDistance() const {
  return _impl->live.maxDistance.load();
}

void PhOusterLidarResource::setMaxDistance(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->live.maxDistance.exchange(metres) != metres)
    notifyPropertyChanged("maxDistance");
}

PhOusterIntensity PhOusterLidarResource::getIntensity() const {
  return static_cast<PhOusterIntensity>(_impl->live.intensity.load());
}

void PhOusterLidarResource::setIntensity(PhOusterIntensity intensity) {
  const int value = static_cast<int>(intensity);
  if (_impl->live.intensity.exchange(value) != value)
    notifyPropertyChanged("intensity");
}

std::string PhOusterLidarResource::getSerialNumber() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->serialNumber;
}

std::string PhOusterLidarResource::getProductLine() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->productLine;
}

std::string PhOusterLidarResource::getFirmware() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->firmware;
}

PH_REGISTRATION {
  // Stored in assets by name, so new values are appended, never inserted.
  PhEnum<PhOusterInput>("OusterInput")
      .module("Ouster")
      .value("Network", PhOusterInput::Network)
      .value("Capture", PhOusterInput::Capture);
  PhEnum<PhOusterIntensity>("OusterIntensity")
      .module("Ouster")
      .value("Reflectivity", PhOusterIntensity::Reflectivity)
      .value("Signal", PhOusterIntensity::Signal)
      .value("NearInfrared", PhOusterIntensity::NearInfrared);

  constexpr int kNetwork = static_cast<int>(PhOusterInput::Network);
  constexpr int kCapture = static_cast<int>(PhOusterInput::Capture);

  PhType<PhOusterLidarResource>("OusterLidarResource")
      .module("Ouster")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .property("input", &PhOusterLidarResource::getInput,
                &PhOusterLidarResource::setInput)
      .meta(PhMeta::Description,
            "The sensor over the network, or a packet capture recorded from "
            "one.")
      .property(
          "hostname",
          [](const PhOusterLidarResource &r) { return r.getHostname(); },
          [](PhOusterLidarResource &r, const std::string &v) {
            r.setHostname(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kNetwork)
      .meta(PhMeta::Description,
            "The sensor's hostname or address, e.g. os-122201000123.local.")
      .property("configureSensor", &PhOusterLidarResource::getConfigureSensor,
                &PhOusterLidarResource::setConfigureSensor)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kNetwork)
      .meta(PhMeta::Description,
            "Set the sensor to send to this computer, on these ports, in this "
            "mode. Off: only listen, for a sensor already set up.")
      .method("lidarModeChoices", &PhOusterLidarResource::lidarModeChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "lidarMode",
          [](const PhOusterLidarResource &r) { return r.getLidarMode(); },
          [](PhOusterLidarResource &r, const std::string &v) {
            r.setLidarMode(v);
          })
      .meta("options_method", "lidarModeChoices")
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kNetwork)
      .meta(PhMeta::Description,
            "Columns per revolution and revolutions per second. Applied when "
            "the sensor is configured.")
      .property("lidarPort", &PhOusterLidarResource::getLidarPort,
                &PhOusterLidarResource::setLidarPort)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 65535.0)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kNetwork)
      .meta(PhMeta::Description, "The port the points arrive on.")
      .property("imuPort", &PhOusterLidarResource::getImuPort,
                &PhOusterLidarResource::setImuPort)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 65535.0)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kNetwork)
      .meta(PhMeta::Description, "The port the IMU arrives on.")
      .property(
          "capturePath",
          [](const PhOusterLidarResource &r) { return r.getCapturePath(); },
          [](PhOusterLidarResource &r, const std::string &v) {
            r.setCapturePath(v);
          })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Packet capture (*.pcap)")
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCapture)
      .meta(PhMeta::Description,
            "A capture of the sensor's packets, as Ouster's tools record it.")
      .property(
          "metadataPath",
          [](const PhOusterLidarResource &r) { return r.getMetadataPath(); },
          [](PhOusterLidarResource &r, const std::string &v) {
            r.setMetadataPath(v);
          })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Ouster metadata (*.json)")
      .meta(PhMeta::Description,
            "The sensor's calibration. For a capture, empty finds the one "
            "beside it; for the network, given, the sensor is not contacted.")
      .property("captureRepeat", &PhOusterLidarResource::getCaptureRepeat,
                &PhOusterLidarResource::setCaptureRepeat)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCapture)
      .meta(PhMeta::Description, "Play the capture again when it ends.")
      .property("captureRate", &PhOusterLidarResource::getCaptureRate,
                &PhOusterLidarResource::setCaptureRate)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 100.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCapture)
      .meta(PhMeta::Description, "How fast to play it: 1 is as recorded.")
      .property("imu", &PhOusterLidarResource::getImu,
                &PhOusterLidarResource::setImu)
      .meta(PhMeta::Description, "Offer the sensor's IMU as a sensor.")
      .property("minDistance", &PhOusterLidarResource::getMinDistance,
                &PhOusterLidarResource::setMinDistance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Returns closer than this are dropped, in metres. 0 keeps them.")
      .property("maxDistance", &PhOusterLidarResource::getMaxDistance,
                &PhOusterLidarResource::setMaxDistance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "Returns further than this are dropped, in metres. 0 keeps them.")
      .property("intensity", &PhOusterLidarResource::getIntensity,
                &PhOusterLidarResource::setIntensity)
      .meta(PhMeta::Description,
            "What a point's intensity carries: calibrated reflectivity, the "
            "return's signal, or the ambient near-infrared.")
      .readonly_property("serialNumber",
                         &PhOusterLidarResource::getSerialNumber)
      .meta(PhMeta::Transient, true)
      .readonly_property("productLine", &PhOusterLidarResource::getProductLine)
      .meta(PhMeta::Transient, true)
      .readonly_property("firmware", &PhOusterLidarResource::getFirmware)
      .meta(PhMeta::Transient, true);
}
