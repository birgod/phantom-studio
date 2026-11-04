#include "PhLidarResource.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <format>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// How long one pump runs before the driver thread looks at its settings again:
// the bound on how long a settings change waits to apply.
constexpr auto kPollTimeout = std::chrono::milliseconds(100);
// A source that failed while running is started again after this.
constexpr auto kAfterFailure = std::chrono::seconds(1);
// A scanner silent for this long is not streaming. Nothing is restarted.
constexpr auto kSilence = std::chrono::seconds(2);
// IMU samples kept on the sensor: a second at 200 Hz and then some, so a graph
// that integrates them loses none between steps.
constexpr size_t kImuHistory = 512;

} // namespace

struct PhLidarResource::Impl {
  PhLidarResource *owner = nullptr;

  mutable std::mutex mutex;
  PhLidarConfig config;
  uint64_t revision = 0;
  bool imu = false;
  PhLidarSensors sensors;
  std::string serialNumber;
  std::string status = "Not in use";
  std::atomic<float> minDistance{0.0f};
  std::atomic<float> maxDistance{0.0f};

  std::condition_variable_any wake;
  std::jthread driver;

  template <typename T> T get(T PhLidarConfig::*field) const {
    std::lock_guard<std::mutex> lock(mutex);
    return config.*field;
  }

  // False when nothing changed, so a setter only restarts on a real edit.
  template <typename T> bool assign(T PhLidarConfig::*field, T value) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (config.*field == value)
        return false;
      config.*field = std::move(value);
      ++revision;
    }
    wake.notify_all();
    return true;
  }

  void restart() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      ++revision;
    }
    wake.notify_all();
  }

  void setStatus(std::string text) {
    std::lock_guard<std::mutex> lock(mutex);
    status = std::move(text);
  }

  void start() {
    if (driver.joinable())
      return;
    driver = std::jthread([this](std::stop_token stop) { run(stop); });
  }

  void stop() {
    if (!driver.joinable())
      return;
    driver.request_stop();
    wake.notify_all();
    driver.join();
    driver = {};
    setStatus("Not in use");
  }

  // The driver thread: (re)start the source when the settings change or it
  // fails, pump it in between, and say whether the scanner is being heard from.
  void run(std::stop_token stop) {
    std::unique_ptr<PhLidar> lidar;
    uint64_t runningRevision = 0;
    bool failing = false;
    std::string failure;
    bool streaming = false;
    bool silenceReported = false;
    auto nextAttempt = Clock::time_point{};
    auto startedAt = Clock::now();

    auto wait = [&](Clock::duration duration) {
      std::unique_lock<std::mutex> lock(mutex);
      wake.wait_for(lock, stop, duration, [] { return false; });
    };
    auto setStreaming = [&](bool now) {
      if (streaming == now)
        return;
      streaming = now;
      owner->setStreaming(now);
    };
    auto close = [&] {
      lidar.reset();
      setStreaming(false);
    };

    while (!stop.stop_requested()) {
      PhLidarConfig current;
      PhLidarSensors currentSensors;
      uint64_t wanted;
      {
        std::lock_guard<std::mutex> lock(mutex);
        current = config;
        currentSensors = sensors;
        wanted = revision;
      }

      // An edit is tried at once, even while waiting out a failure.
      if (wanted != runningRevision) {
        close();
        nextAttempt = {};
      }

      if (!lidar) {
        if (Clock::now() < nextAttempt) {
          wait(kPollTimeout);
          continue;
        }
        std::string why;
        try {
          lidar = owner->openLidar(current, currentSensors, why);
        } catch (const std::exception &e) {
          why = e.what();
        }
        runningRevision = wanted;
        if (!lidar) {
          // Once per reason: a file that stays missing says so once, and a
          // different failure after it is news again.
          if (!failing || why != failure)
            PH_LOG_WARN("lidar: {} -- retrying", why);
          failing = true;
          failure = why;
          setStatus(why);
          nextAttempt = Clock::now() + owner->retryInterval(current);
          continue;
        }
        PH_LOG_INFO("lidar: listening for {}", lidar->source());
        setStatus(std::format("Listening for {}", lidar->source()));
        failing = false;
        silenceReported = false;
        startedAt = Clock::now();
      }

      bool healthy = true;
      try {
        healthy = lidar->pump(kPollTimeout);
      } catch (const std::exception &e) {
        PH_LOG_WARN("lidar: {}: {}", lidar->source(), e.what());
        healthy = false;
      }
      if (!healthy) {
        setStatus(std::format("{} failed", lidar->source()));
        close();
        nextAttempt = Clock::now() + kAfterFailure;
        continue;
      }

      const auto last = lidar->lastData();
      const bool heard =
          last != Clock::time_point{} && Clock::now() - last < kSilence;
      setStreaming(heard);
      if (heard) {
        if (silenceReported)
          setStatus(std::format("Hearing {}", lidar->source()));
        silenceReported = false;
        noteSerial(*lidar);
      } else if (!silenceReported && !lidar->finished() &&
                 Clock::now() - startedAt > kSilence) {
        PH_LOG_WARN("lidar: nothing from {} yet -- is it sending here?",
                    lidar->source());
        setStatus(std::format("Nothing from {}", lidar->source()));
        silenceReported = true;
      } else if (lidar->finished()) {
        setStatus(std::format("{} played to the end", lidar->source()));
      }
    }
    close();
  }

  void noteSerial(PhLidar &lidar) {
    std::string serial = lidar.serialNumber();
    if (serial.empty())
      return;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (serial == serialNumber)
        return;
      serialNumber = serial;
      status = std::format("{} ({})", lidar.source(), serial);
    }
    PH_LOG_INFO("lidar: {} is serial number {}", lidar.source(), serial);
  }

  void declareSensors() {
    PhLidarSensors declared;
    {
      std::lock_guard<std::mutex> lock(mutex);
      // Kept across a redeclaration, so a consumer holding one keeps receiving
      // from it.
      declared.points = sensors.points
                            ? sensors.points
                            : std::make_shared<PhPointCloudSensor>("Points");
      if (imu)
        declared.imu = sensors.imu
                           ? sensors.imu
                           : std::make_shared<PhImuSensor>("IMU", kImuHistory);
      sensors = declared;
    }
    // The scanner is the device: its frame, turned into the device's optical
    // convention. The IMU is reported in the scanner's frame too.
    declared.points->setToDevice(phSensorScannerToOptical());
    std::vector<std::shared_ptr<PhSensor>> list{declared.points};
    if (declared.imu) {
      declared.imu->setToDevice(phSensorScannerToOptical());
      list.push_back(declared.imu);
    }
    owner->setSensors(std::move(list));
  }
};

namespace {

// Every resource whose driver may be running, for stopAll().
std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhLidarResource::Impl>> g_live;

} // namespace

PhLidarResource::PhLidarResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->declareSensors();
  std::lock_guard<std::mutex> lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhLidarResource::~PhLidarResource() { _impl->stop(); }

void PhLidarResource::stopAll(
    const std::function<bool(PhLidarResource &)> &which) {
  std::vector<std::shared_ptr<Impl>> live;
  {
    std::lock_guard<std::mutex> lock(g_liveMutex);
    for (const auto &weak : g_live)
      if (auto impl = weak.lock())
        live.push_back(std::move(impl));
  }
  for (auto &impl : live)
    if (which(*impl->owner))
      impl->stop();
}

void PhLidarResource::onEnable() { _impl->start(); }

void PhLidarResource::onDisable() { _impl->stop(); }

void PhLidarResource::stopLidar() { _impl->stop(); }

void PhLidarResource::restartLidar() { _impl->restart(); }

void PhLidarResource::declareImu(bool enabled) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->imu == enabled)
      return;
    _impl->imu = enabled;
  }
  _impl->declareSensors();
  _impl->restart();
}

PhLidarInput PhLidarResource::getInput() const {
  return _impl->get(&PhLidarConfig::input);
}
void PhLidarResource::setInput(PhLidarInput input) {
  if (_impl->assign(&PhLidarConfig::input, input))
    notifyPropertyChanged("input");
}

std::string PhLidarResource::getCapturePath() const {
  return _impl->get(&PhLidarConfig::capturePath);
}
void PhLidarResource::setCapturePath(const std::string &path) {
  if (_impl->assign(&PhLidarConfig::capturePath, path))
    notifyPropertyChanged("capturePath");
}

bool PhLidarResource::getCaptureRepeat() const {
  return _impl->get(&PhLidarConfig::captureRepeat);
}
void PhLidarResource::setCaptureRepeat(bool repeat) {
  if (_impl->assign(&PhLidarConfig::captureRepeat, repeat))
    notifyPropertyChanged("captureRepeat");
}

float PhLidarResource::getCaptureRate() const {
  return _impl->get(&PhLidarConfig::captureRate);
}
void PhLidarResource::setCaptureRate(float rate) {
  if (_impl->assign(&PhLidarConfig::captureRate,
                    std::clamp(rate, 0.01f, maxCaptureRate())))
    notifyPropertyChanged("captureRate");
}

float PhLidarResource::getMinDistance() const {
  return _impl->minDistance.load();
}
void PhLidarResource::setMinDistance(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->minDistance.exchange(metres) == metres)
    return;
  if (distanceRestarts())
    _impl->restart();
  notifyPropertyChanged("minDistance");
}

float PhLidarResource::getMaxDistance() const {
  return _impl->maxDistance.load();
}
void PhLidarResource::setMaxDistance(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->maxDistance.exchange(metres) == metres)
    return;
  if (distanceRestarts())
    _impl->restart();
  notifyPropertyChanged("maxDistance");
}

std::string PhLidarResource::getSerialNumber() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->serialNumber;
}

std::string PhLidarResource::getStatus() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->status;
}

PH_REGISTRATION {
  constexpr int kCapture = static_cast<int>(PhLidarInput::Capture);

  // No constructor: what can be created is a plugin's scanner type.
  PhType<PhLidarResource>("LidarResource")
      .module("Resource")
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .property("input", &PhLidarResource::getInput, &PhLidarResource::setInput)
      .meta(PhMeta::Description,
            "The scanner over the network, or a packet capture recorded from "
            "one.")
      .property("capturePath", &PhLidarResource::getCapturePath,
                &PhLidarResource::setCapturePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Packet capture (*.pcap *.pcapng)")
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCapture)
      .meta(PhMeta::Description,
            "A capture of the scanner's packets, as Wireshark, tcpdump or the "
            "maker's tools record it.")
      .property("captureRepeat", &PhLidarResource::getCaptureRepeat,
                &PhLidarResource::setCaptureRepeat)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCapture)
      .meta(PhMeta::Description, "Play the capture again when it ends.")
      .property("captureRate", &PhLidarResource::getCaptureRate,
                &PhLidarResource::setCaptureRate)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 100.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCapture)
      .meta(PhMeta::Description, "How fast to play it: 1 is as recorded.")
      .property("minDistance", &PhLidarResource::getMinDistance,
                &PhLidarResource::setMinDistance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Returns closer than this are dropped, in metres. 0: the scanner's "
            "own minimum.")
      .property("maxDistance", &PhLidarResource::getMaxDistance,
                &PhLidarResource::setMaxDistance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 1.0)
      .meta(
          PhMeta::Description,
          "Returns further than this are dropped, in metres. 0: the scanner's "
          "own maximum.")
      .readonly_property("serialNumber", &PhLidarResource::getSerialNumber)
      .meta(PhMeta::Transient, true)
      .readonly_property("status", &PhLidarResource::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "What the driver is listening for, or why it cannot.");
}
