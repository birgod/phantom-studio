#include "resource/device/PhLidarResource.hpp"

#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <mutex>
#include <vector>

namespace {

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
  bool imu = false;
  PhLidarSensors sensors;
  std::string serialNumber;
  std::atomic<float> minDistance{0.0f};
  std::atomic<float> maxDistance{0.0f};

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
    }
    owner->restartDriver();
    return true;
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
    }
    PH_LOG_INFO("lidar: {} is serial number {}", lidar.source(), serial);
    owner->status().ok(std::format("{} ({})", lidar.source(), serial));
    owner->notifyPropertyChanged("serialNumber");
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

// The scanner as the device's thread runs it.
using Clock = PhDeviceResource::Clock;

class LidarDriver final : public PhDeviceResource::Driver {
public:
  LidarDriver(PhLidarResource::Impl &impl, std::unique_ptr<PhLidar> lidar)
      : _impl(impl), _lidar(std::move(lidar)) {}

  bool pump(std::chrono::milliseconds budget) override {
    const bool healthy = _lidar->pump(budget);
    if (healthy && lastHeard() != Clock::time_point{})
      _impl.noteSerial(*_lidar);
    return healthy;
  }
  Clock::time_point lastHeard() const override { return _lidar->lastData(); }
  bool ended() const override { return _lidar->finished(); }
  std::string describe() const override {
    const std::string serial = _lidar->serialNumber();
    return serial.empty() ? _lidar->source()
                          : std::format("{} ({})", _lidar->source(), serial);
  }

private:
  PhLidarResource::Impl &_impl;
  std::unique_ptr<PhLidar> _lidar;
};

} // namespace

PhLidarResource::PhLidarResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->declareSensors();
}

PhLidarResource::~PhLidarResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhLidarResource::openDriver(std::string &why) {
  PhLidarConfig config;
  PhLidarSensors sensors;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    config = _impl->config;
    sensors = _impl->sensors;
  }
  auto lidar = openLidar(config, sensors, why);
  if (!lidar)
    return nullptr;
  return std::make_unique<LidarDriver>(*_impl, std::move(lidar));
}

std::chrono::milliseconds PhLidarResource::silenceTimeout() const {
  return kSilence;
}

void PhLidarResource::declareImu(bool enabled) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->imu == enabled)
      return;
    _impl->imu = enabled;
  }
  _impl->declareSensors();
  restartDriver();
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
    restartDriver();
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
    restartDriver();
  notifyPropertyChanged("maxDistance");
}

std::string PhLidarResource::getSerialNumber() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->serialNumber;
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
      .meta(PhMeta::Transient, true);
}
