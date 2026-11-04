#include "PhRSLidarResource.hpp"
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
#include <mutex>
#include <set>
#include <thread>

#include <rs_driver/api/lidar_driver.hpp>
#include <rs_driver/msg/point_cloud_msg.hpp>

namespace rs = robosense::lidar;

namespace {

using Clock = std::chrono::steady_clock;
using Cloud = PointCloudT<PointXYZI>;

// How long the driver thread sleeps before it looks at its settings again:
// the bound on how long a settings change waits to apply.
constexpr auto kPollTimeout = std::chrono::milliseconds(100);
// How long a driver that would not start waits before it is tried again.
constexpr auto kRetryInterval = std::chrono::seconds(1);
// A scanner silent for this long is not streaming. Nothing is restarted: the
// sockets stay open, and it streams again as soon as it is back.
constexpr auto kSilence = std::chrono::seconds(2);
// IMU samples kept on the sensor: a second at 200 Hz and then some, so a graph
// that integrates them loses none between steps.
constexpr size_t kImuHistory = 512;
// rs_driver's accelerations are in g (its Airy decoder scales the raw counts
// by the full-scale range in g).
constexpr float kStandardGravity = 9.80665f;

// The models rs_driver decodes, by the name it gives them. Never handed to
// rs::strToLidarType: it exits the process on a name it does not know.
struct Model {
  const char *name;
  rs::LidarType type;
  const char *label;
};

constexpr Model kModels[] = {
    {"RSAIRY", rs::LidarType::RSAIRY, "Airy"},
    {"RSAIRYLITE_ETH", rs::LidarType::RSAIRYLITE_ETH, "Airy Lite (Ethernet)"},
    {"RSFAIRY", rs::LidarType::RSFAIRY, "Fairy"},
    {"RSHELIOS", rs::LidarType::RSHELIOS, "Helios 32"},
    {"RSHELIOS_16P", rs::LidarType::RSHELIOS_16P, "Helios 16P"},
    {"RSBP", rs::LidarType::RSBP, "Bpearl"},
    {"RS16", rs::LidarType::RS16, "RS-LiDAR-16"},
    {"RS32", rs::LidarType::RS32, "RS-LiDAR-32"},
    {"RS48", rs::LidarType::RS48, "Ruby 48"},
    {"RS80", rs::LidarType::RS80, "Ruby Lite (80)"},
    {"RS128", rs::LidarType::RS128, "Ruby (128)"},
    {"RSP48", rs::LidarType::RSP48, "Ruby Plus 48"},
    {"RSP80", rs::LidarType::RSP80, "Ruby Plus 80"},
    {"RSP128", rs::LidarType::RSP128, "Ruby Plus 128"},
    {"RSM1", rs::LidarType::RSM1, "M1"},
    {"RSM1_JUMBO", rs::LidarType::RSM1_JUMBO, "M1 (jumbo frames)"},
    {"RSM2", rs::LidarType::RSM2, "M2"},
    {"RSM3", rs::LidarType::RSM3, "M3"},
    {"RSE1", rs::LidarType::RSE1, "E1"},
    {"RSMX", rs::LidarType::RSMX, "MX"},
    {"RSEMX", rs::LidarType::RSEMX, "EMX"},
};

const Model *findModel(const std::string &name) {
  for (const Model &model : kModels)
    if (name == model.name)
      return &model;
  return nullptr;
}

// What a driver is started with. A change restarts it.
struct Config {
  std::string model = "RSAIRY";
  PhRSLidarInput input = PhRSLidarInput::Network;
  std::string hostAddress = "0.0.0.0";
  std::string groupAddress = "0.0.0.0";
  int msopPort = 6699;
  int difopPort = 7788;
  int imuPort = 0;
  std::string capturePath;
  bool captureRepeat = true;
  float captureRate = 1.0f;
  float minDistance = 0.0f;
  float maxDistance = 0.0f;
  bool useLidarClock = false;

  bool operator==(const Config &) const = default;
};

struct Sensors {
  std::shared_ptr<PhPointCloudSensor> points;
  std::shared_ptr<PhImuSensor> imu;
};

// "where the packets come from", for the log.
std::string sourceOf(const Config &config) {
  if (config.input == PhRSLidarInput::Capture)
    return config.capturePath;
  return config.hostAddress + ":" + std::to_string(config.msopPort);
}

std::string hex(const uint8_t *bytes, size_t size) {
  static constexpr char kDigits[] = "0123456789ABCDEF";
  std::string text;
  for (size_t i = 0; i < size; ++i) {
    text += kDigits[bytes[i] >> 4];
    text += kDigits[bytes[i] & 0x0f];
  }
  return text;
}

// libpcap reads a file name in the local code page on Windows unless told
// otherwise; the engine's paths are UTF-8 everywhere.
void readPathsAsUtf8() {
#ifdef _WIN32
  static std::once_flag once;
  std::call_once(once, [] {
    char error[PCAP_ERRBUF_SIZE];
    if (pcap_init(PCAP_CHAR_ENC_UTF_8, error) != 0)
      PH_LOG_WARN("rslidar: libpcap will not read UTF-8 paths: {}", error);
  });
#endif
}

int64_t toNs(double seconds) {
  return static_cast<int64_t>(std::llround(seconds * 1e9));
}

// A running driver: rs_driver's threads and the turn from what they decode to
// what the sensors publish. Made and destroyed on the driver thread.
class Session {
public:
  // Null when it cannot start; `why` then says so, for the caller to log once
  // rather than once per retry.
  static std::unique_ptr<Session> start(Config config, const Sensors &sensors,
                                        const std::atomic<int> &minIntensity,
                                        std::string &why) {
    const Model *model = findModel(config.model);
    if (!model) {
      why = "'" + config.model + "' is not a RoboSense model";
      return nullptr;
    }
    if (config.input == PhRSLidarInput::Capture) {
      if (config.capturePath.empty()) {
        why = "no capture file chosen";
        return nullptr;
      }
      // project:// and the other virtual roots, as every path field takes.
      const std::filesystem::path file =
          PhFilePath::resolve(config.capturePath);
      std::error_code error;
      if (!std::filesystem::is_regular_file(file, error)) {
        why = config.capturePath + " does not exist";
        return nullptr;
      }
      config.capturePath = PhFilePath::toUtf8(file);
      readPathsAsUtf8();
    }
    auto session =
        std::unique_ptr<Session>(new Session(config, sensors, minIntensity));
    if (!session->open(*model, why))
      return nullptr;
    return session;
  }

  ~Session() { _driver.stop(); }

  // When the last cloud or IMU sample arrived; the epoch before any did.
  Clock::time_point lastData() const {
    return Clock::time_point(Clock::duration(_lastData.load()));
  }

  // The scanner's serial number, once its DIFOP has been decoded.
  std::string serialNumber() {
    rs::DeviceInfo info;
    if (!_driver.getDeviceInfo(info))
      return {};
    return hex(info.sn, sizeof(info.sn));
  }

private:
  Session(const Config &config, const Sensors &sensors,
          const std::atomic<int> &minIntensity)
      : _config(config), _sensors(sensors), _minIntensity(minIntensity) {}

  bool open(const Model &model, std::string &why) {
    rs::RSDriverParam param;
    param.lidar_type = model.type;
    param.input_type = _config.input == PhRSLidarInput::Capture
                           ? rs::InputType::PCAP_FILE
                           : rs::InputType::ONLINE_LIDAR;
    param.frame_id = "rslidar";
    rs::RSInputParam &input = param.input_param;
    input.msop_port = static_cast<uint16_t>(_config.msopPort);
    input.difop_port = static_cast<uint16_t>(_config.difopPort);
    input.imu_port = static_cast<uint16_t>(_sensors.imu ? _config.imuPort : 0);
    input.host_address = _config.hostAddress;
    input.group_address = _config.groupAddress;
    input.pcap_path = _config.capturePath;
    input.pcap_repeat = _config.captureRepeat;
    input.pcap_rate = _config.captureRate;
    rs::RSDecoderParam &decoder = param.decoder_param;
    decoder.min_distance = _config.minDistance;
    decoder.max_distance = _config.maxDistance;
    decoder.use_lidar_clock = _config.useLidarClock;
    // NaN returns hold a scanner's grid in place; a point cloud has none.
    decoder.dense_points = true;

    _driver.regPointCloudCallback(
        [this] { return takeCloud(); },
        [this](std::shared_ptr<Cloud> cloud) { onCloud(std::move(cloud)); });
    if (input.imu_port != 0)
      _driver.regImuDataCallback(
          [this] { return takeImu(); },
          [this](const std::shared_ptr<rs::ImuData> &data) { onImu(data); });
    _driver.regExceptionCallback(
        [this](const rs::Error &error) { onError(error); });

    if (!_driver.init(param)) {
      std::lock_guard<std::mutex> lock(_mutex);
      if (!_initError.empty())
        why = _initError;
      else if (_config.input == PhRSLidarInput::Capture)
        why = "could not open " + _config.capturePath;
      else
        why = "could not listen on " + _config.hostAddress + " ports " +
              std::to_string(_config.msopPort) + " / " +
              std::to_string(_config.difopPort) +
              " (another program or asset may have them)";
      return false;
    }
    if (!_driver.start()) {
      why = "the driver did not start";
      return false;
    }
    return true;
  }

  // ── On rs_driver's threads ─────────────────────────────────────────────
  // It asks for a cloud to fill, hands it back filled (onCloud), and asks for
  // the next: one buffer goes round, its points already reserved.
  std::shared_ptr<Cloud> takeCloud() {
    std::lock_guard<std::mutex> lock(_mutex);
    return _spareCloud ? std::exchange(_spareCloud, nullptr)
                       : std::make_shared<Cloud>();
  }

  std::shared_ptr<rs::ImuData> takeImu() {
    std::lock_guard<std::mutex> lock(_mutex);
    return _spareImu ? std::exchange(_spareImu, nullptr)
                     : std::make_shared<rs::ImuData>();
  }

  void onCloud(std::shared_ptr<Cloud> cloud) {
    const int threshold = _minIntensity.load(std::memory_order_relaxed);
    PhByteArray bytes(cloud->points.size() * sizeof(PhPointCloud::PackedPoint));
    auto *out = bytes.data();
    uint32_t count = 0;
    for (const PointXYZI &p : cloud->points) {
      if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
          p.intensity < threshold)
        continue;
      PhPointCloud::PackedPoint point;
      point.position = PhVector3f(p.x, p.y, p.z);
      point.intensity = static_cast<float>(p.intensity);
      std::memcpy(out + count * sizeof(point), &point, sizeof(point));
      ++count;
    }
    auto points = std::make_shared<PhPointCloud>();
    points->setPackedPoints(std::move(bytes), count);
    points->setFrameId(cloud->frame_id);

    PhPointCloudFrame frame;
    frame.stamp.sequence = cloud->seq;
    if (_config.useLidarClock)
      frame.stamp.deviceTimeNs = toNs(cloud->timestamp);
    points->setTimestampNs(
        static_cast<uint64_t>(std::max<int64_t>(0, toNs(cloud->timestamp))));
    frame.points = std::move(points);
    frame.minRange = _config.minDistance;
    frame.maxRange = _config.maxDistance;
    _sensors.points->publish(std::move(frame));
    arrived();

    std::lock_guard<std::mutex> lock(_mutex);
    _spareCloud = std::move(cloud);
  }

  void onImu(const std::shared_ptr<rs::ImuData> &data) {
    if (_sensors.imu) {
      PhImuFrame frame;
      frame.accel =
          PhVector3f(data->linear_acceleration_x, data->linear_acceleration_y,
                     data->linear_acceleration_z) *
          kStandardGravity;
      frame.gyro =
          PhVector3f(data->angular_velocity_x, data->angular_velocity_y,
                     data->angular_velocity_z);
      frame.hasAccel = true;
      frame.hasGyro = true;
      if (_config.useLidarClock)
        frame.stamp.deviceTimeNs = toNs(data->timestamp);
      _sensors.imu->publish(std::move(frame));
      arrived();
    }
    std::lock_guard<std::mutex> lock(_mutex);
    _spareImu = data;
  }

  // Each problem once per session: rs_driver repeats most of them for every
  // packet. Silence (MSOP timeout) is the driver thread's to report -- it
  // knows when it ends.
  void onError(const rs::Error &error) {
    switch (error.error_code) {
    case rs::ERRCODE_SUCCESS:
    case rs::ERRCODE_PCAPREPEAT:
    case rs::ERRCODE_MSOPTIMEOUT:
      return;
    default:
      break;
    }
    {
      std::lock_guard<std::mutex> lock(_mutex);
      if (!_reported.insert(error.error_code).second)
        return;
      if (error.error_code == rs::ERRCODE_PCAPWRONGPATH) {
        _initError = "could not open " + _config.capturePath;
        return; // start() says so
      }
    }
    switch (error.error_code) {
    case rs::ERRCODE_PCAPEXIT:
      PH_LOG_INFO("rslidar: {} played to the end", _config.capturePath);
      break;
    case rs::ERRCODE_NODIFOPRECV:
      PH_LOG_WARN("rslidar: points arrive on port {} but no calibration on "
                  "{} -- check the DIFOP port",
                  _config.msopPort, _config.difopPort);
      break;
    case rs::ERRCODE_WRONGMSOPLEN:
    case rs::ERRCODE_WRONGMSOPID:
    case rs::ERRCODE_WRONGDIFOPLEN:
    case rs::ERRCODE_WRONGDIFOPID:
      PH_LOG_WARN("rslidar: {} packets do not look like a {} ({}) -- check "
                  "the model",
                  sourceOf(_config), _config.model, error.toString());
      break;
    default:
      PH_LOG_WARN("rslidar: {}: {}", sourceOf(_config), error.toString());
      break;
    }
  }

  void arrived() {
    _lastData.store(Clock::now().time_since_epoch().count(),
                    std::memory_order_relaxed);
  }

  const Config _config;
  const Sensors _sensors;
  const std::atomic<int> &_minIntensity;
  std::atomic<Clock::rep> _lastData{0};

  std::mutex _mutex;
  std::shared_ptr<Cloud> _spareCloud;
  std::shared_ptr<rs::ImuData> _spareImu;
  std::set<int> _reported;
  std::string _initError;

  // Last: its threads call into everything above, and stop() joins them.
  rs::LidarDriver<Cloud> _driver;
};

} // namespace

struct PhRSLidarResource::Impl {
  PhRSLidarResource *owner = nullptr;

  mutable std::mutex mutex;
  Config config;
  uint64_t configRevision = 0;
  Sensors sensors;
  std::string serialNumber;
  std::atomic<int> minIntensity{0};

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

  // The driver thread: (re)start rs_driver when the config changes or it would
  // not start, and say whether the scanner is being heard from.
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
        session = Session::start(config, current, minIntensity, why);
        if (!session) {
          // Once per reason: a file that stays missing says so once, and a
          // different failure after it is news again.
          if (!failing || why != failure)
            PH_LOG_WARN("rslidar: {} -- retrying every second", why);
          failing = true;
          failure = why;
          nextAttempt = Clock::now() + kRetryInterval;
          runningRevision = revision;
          continue;
        }
        PH_LOG_INFO("rslidar: listening for a {} on {}", config.model,
                    sourceOf(config));
        failing = false;
        silenceReported = false;
        runningRevision = revision;
        startedAt = Clock::now();
      }

      const auto last = session->lastData();
      const bool heard =
          last != Clock::time_point{} && Clock::now() - last < kSilence;
      setStreaming(heard);
      if (heard) {
        silenceReported = false;
      } else if (!silenceReported && Clock::now() - startedAt > kSilence) {
        PH_LOG_WARN("rslidar: nothing from {} yet -- is the {} streaming "
                    "there?",
                    sourceOf(config), config.model);
        silenceReported = true;
      }

      if (heard) {
        std::string serial = session->serialNumber();
        bool changed = false;
        {
          std::lock_guard<std::mutex> lock(mutex);
          if (!serial.empty() && serial != serialNumber) {
            serialNumber = std::move(serial);
            changed = true;
          }
        }
        if (changed)
          PH_LOG_INFO("rslidar: {} is serial number {}", sourceOf(config),
                      getSerial());
      }
      wait(kPollTimeout);
    }
    session.reset();
    setStreaming(false);
  }

  std::string getSerial() const {
    std::lock_guard<std::mutex> lock(mutex);
    return serialNumber;
  }
};

namespace {

// Every resource whose driver may be running, for stopAll().
std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhRSLidarResource::Impl>> g_live;

} // namespace

PhRSLidarResource::PhRSLidarResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  declareSensors();
  std::lock_guard<std::mutex> lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhRSLidarResource::~PhRSLidarResource() { _impl->stopDriver(); }

void PhRSLidarResource::stopAll() {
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

void PhRSLidarResource::onEnable() { _impl->startDriver(); }

void PhRSLidarResource::onDisable() { _impl->stopDriver(); }

void PhRSLidarResource::declareSensors() {
  Sensors sensors;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    // Kept across a redeclaration, so a consumer holding one keeps receiving
    // from it.
    const Sensors &old = _impl->sensors;
    sensors.points = old.points
                         ? old.points
                         : std::make_shared<PhPointCloudSensor>("Points");
    if (_impl->config.imuPort != 0)
      sensors.imu =
          old.imu ? old.imu : std::make_shared<PhImuSensor>("IMU", kImuHistory);
    _impl->sensors = sensors;
  }
  // The scanner is the device: its frame, turned into the device's optical
  // convention. The IMU is reported in the scanner's frame too.
  sensors.points->setToDevice(phSensorScannerToOptical());
  std::vector<std::shared_ptr<PhSensor>> declared{sensors.points};
  if (sensors.imu) {
    sensors.imu->setToDevice(phSensorScannerToOptical());
    declared.push_back(sensors.imu);
  }
  setSensors(std::move(declared));
}

void PhRSLidarResource::configured(const char *property, bool redeclare) {
  if (redeclare)
    declareSensors();
  notifyPropertyChanged(property);
}

const std::string &PhRSLidarResource::getModel() const {
  return _impl->config.model;
}

void PhRSLidarResource::setModel(const std::string &model) {
  if (!findModel(model)) {
    PH_LOG_WARN("rslidar: '{}' is not a RoboSense model", model);
    return;
  }
  if (_impl->assign(&Config::model, model))
    configured("model", false);
}

std::string PhRSLidarResource::modelChoices() const {
  std::string list;
  for (const Model &model : kModels) {
    if (!list.empty())
      list += '\n';
    list += std::string(model.name) + "\t" + model.label;
  }
  return list;
}

PhRSLidarInput PhRSLidarResource::getInput() const {
  return _impl->get(&Config::input);
}

void PhRSLidarResource::setInput(PhRSLidarInput input) {
  if (_impl->assign(&Config::input, input))
    configured("input", false);
}

const std::string &PhRSLidarResource::getHostAddress() const {
  return _impl->config.hostAddress;
}

void PhRSLidarResource::setHostAddress(const std::string &address) {
  if (_impl->assign(&Config::hostAddress,
                    address.empty() ? std::string("0.0.0.0") : address))
    configured("hostAddress", false);
}

const std::string &PhRSLidarResource::getGroupAddress() const {
  return _impl->config.groupAddress;
}

void PhRSLidarResource::setGroupAddress(const std::string &address) {
  if (_impl->assign(&Config::groupAddress,
                    address.empty() ? std::string("0.0.0.0") : address))
    configured("groupAddress", false);
}

int PhRSLidarResource::getMsopPort() const {
  return _impl->get(&Config::msopPort);
}

void PhRSLidarResource::setMsopPort(int port) {
  if (_impl->assign(&Config::msopPort, std::clamp(port, 1, 65535)))
    configured("msopPort", false);
}

int PhRSLidarResource::getDifopPort() const {
  return _impl->get(&Config::difopPort);
}

void PhRSLidarResource::setDifopPort(int port) {
  if (_impl->assign(&Config::difopPort, std::clamp(port, 0, 65535)))
    configured("difopPort", false);
}

int PhRSLidarResource::getImuPort() const {
  return _impl->get(&Config::imuPort);
}

void PhRSLidarResource::setImuPort(int port) {
  // The IMU sensor exists while there is a port to hear it on.
  if (_impl->assign(&Config::imuPort, std::clamp(port, 0, 65535)))
    configured("imuPort", true);
}

const std::string &PhRSLidarResource::getCapturePath() const {
  return _impl->config.capturePath;
}

void PhRSLidarResource::setCapturePath(const std::string &path) {
  if (_impl->assign(&Config::capturePath, path))
    configured("capturePath", false);
}

bool PhRSLidarResource::getCaptureRepeat() const {
  return _impl->get(&Config::captureRepeat);
}

void PhRSLidarResource::setCaptureRepeat(bool repeat) {
  if (_impl->assign(&Config::captureRepeat, repeat))
    configured("captureRepeat", false);
}

float PhRSLidarResource::getCaptureRate() const {
  return _impl->get(&Config::captureRate);
}

void PhRSLidarResource::setCaptureRate(float rate) {
  // rs_driver's own bounds: past 10 it plays as fast as it reads.
  if (_impl->assign(&Config::captureRate, std::clamp(rate, 0.01f, 10.0f)))
    configured("captureRate", false);
}

float PhRSLidarResource::getMinDistance() const {
  return _impl->get(&Config::minDistance);
}

void PhRSLidarResource::setMinDistance(float metres) {
  if (_impl->assign(&Config::minDistance, std::max(0.0f, metres)))
    configured("minDistance", false);
}

float PhRSLidarResource::getMaxDistance() const {
  return _impl->get(&Config::maxDistance);
}

void PhRSLidarResource::setMaxDistance(float metres) {
  if (_impl->assign(&Config::maxDistance, std::max(0.0f, metres)))
    configured("maxDistance", false);
}

int PhRSLidarResource::getMinIntensity() const {
  return _impl->minIntensity.load();
}

void PhRSLidarResource::setMinIntensity(int intensity) {
  intensity = std::clamp(intensity, 0, 255);
  if (_impl->minIntensity.exchange(intensity) != intensity)
    notifyPropertyChanged("minIntensity");
}

bool PhRSLidarResource::getUseLidarClock() const {
  return _impl->get(&Config::useLidarClock);
}

void PhRSLidarResource::setUseLidarClock(bool enabled) {
  if (_impl->assign(&Config::useLidarClock, enabled))
    configured("useLidarClock", false);
}

std::string PhRSLidarResource::getSerialNumber() const {
  return _impl->getSerial();
}

PH_REGISTRATION {
  // Stored in assets by name, so new inputs are appended, never inserted.
  PhEnum<PhRSLidarInput>("RSLidarInput")
      .module("RSLidar")
      .value("Network", PhRSLidarInput::Network)
      .value("Capture", PhRSLidarInput::Capture);

  constexpr int kNetwork = static_cast<int>(PhRSLidarInput::Network);
  constexpr int kCapture = static_cast<int>(PhRSLidarInput::Capture);

  PhType<PhRSLidarResource>("RSLidarResource")
      .module("RSLidar")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .method("modelChoices", &PhRSLidarResource::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "model", [](const PhRSLidarResource &r) { return r.getModel(); },
          [](PhRSLidarResource &r, const std::string &v) { r.setModel(v); })
      .meta("options_method", "modelChoices")
      .meta(PhMeta::Description,
            "Which scanner it is. The packets do not say, and each model's "
            "are laid out differently.")
      .property("input", &PhRSLidarResource::getInput,
                &PhRSLidarResource::setInput)
      .meta(PhMeta::Description,
            "The scanner over the network, or a packet capture recorded from "
            "one.")
      .property(
          "hostAddress",
          [](const PhRSLidarResource &r) { return r.getHostAddress(); },
          [](PhRSLidarResource &r, const std::string &v) {
            r.setHostAddress(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kNetwork)
      .meta(PhMeta::Description,
            "This computer's address to listen on. 0.0.0.0 listens on every "
            "interface.")
      .property(
          "groupAddress",
          [](const PhRSLidarResource &r) { return r.getGroupAddress(); },
          [](PhRSLidarResource &r, const std::string &v) {
            r.setGroupAddress(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kNetwork)
      .meta(PhMeta::Description,
            "The multicast group the scanner sends to, if it does. 0.0.0.0 "
            "for none.")
      .property("msopPort", &PhRSLidarResource::getMsopPort,
                &PhRSLidarResource::setMsopPort)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 65535.0)
      .meta(PhMeta::Description,
            "The port the scanner sends its points (MSOP) to.")
      .property("difopPort", &PhRSLidarResource::getDifopPort,
                &PhRSLidarResource::setDifopPort)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 65535.0)
      .meta(PhMeta::Description,
            "The port the scanner sends its calibration and state (DIFOP) "
            "to. Points wait for it.")
      .property("imuPort", &PhRSLidarResource::getImuPort,
                &PhRSLidarResource::setImuPort)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 65535.0)
      .meta(PhMeta::Description,
            "The port the scanner sends its IMU to (6688 on an Airy). 0: no "
            "IMU sensor.")
      .property(
          "capturePath",
          [](const PhRSLidarResource &r) { return r.getCapturePath(); },
          [](PhRSLidarResource &r, const std::string &v) {
            r.setCapturePath(v);
          })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Packet capture (*.pcap *.pcapng)")
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCapture)
      .meta(PhMeta::Description,
            "A capture of the scanner's packets, as Wireshark or tcpdump "
            "record it.")
      .property("captureRepeat", &PhRSLidarResource::getCaptureRepeat,
                &PhRSLidarResource::setCaptureRepeat)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCapture)
      .meta(PhMeta::Description, "Play the capture again when it ends.")
      .property("captureRate", &PhRSLidarResource::getCaptureRate,
                &PhRSLidarResource::setCaptureRate)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCapture)
      .meta(PhMeta::Description, "How fast to play it: 1 is as recorded.")
      .property("minDistance", &PhRSLidarResource::getMinDistance,
                &PhRSLidarResource::setMinDistance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Returns closer than this are dropped, in metres. 0: the "
            "scanner's own minimum.")
      .property("maxDistance", &PhRSLidarResource::getMaxDistance,
                &PhRSLidarResource::setMaxDistance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "Returns further than this are dropped, in metres. 0: the "
            "scanner's own maximum.")
      .property("minIntensity", &PhRSLidarResource::getMinIntensity,
                &PhRSLidarResource::setMinIntensity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 255.0)
      .meta(PhMeta::Description,
            "Returns weaker than this are dropped (0-255). 0 keeps them all.")
      .property("useLidarClock", &PhRSLidarResource::getUseLidarClock,
                &PhRSLidarResource::setUseLidarClock)
      .meta(PhMeta::Description,
            "Stamp samples with the scanner's clock (synchronised by PTP or "
            "GPS) rather than when they arrived.")
      .readonly_property("serialNumber", &PhRSLidarResource::getSerialNumber)
      .meta(PhMeta::Transient, true);
}
