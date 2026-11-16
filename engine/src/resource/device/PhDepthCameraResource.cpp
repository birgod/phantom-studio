#include "resource/device/PhDepthCameraResource.hpp"

#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <mutex>

namespace {

using Clock = std::chrono::steady_clock;

// A streaming camera silent for this long has gone (unplugged, or the link
// reset), and is started again from scratch.
constexpr auto kStallTimeout = std::chrono::seconds(3);
// IMU samples kept on the sensor: about a second at 500 Hz, so a graph that
// integrates them loses none between steps.
constexpr size_t kImuHistory = 512;
// The dropdowns ask on every panel refresh, and enumerating USB is not free.
constexpr auto kListCacheTime = std::chrono::seconds(2);

// A mode dropdown: the camera's default first, then every mode in `modes`. The
// chosen one stays listed when this camera cannot run it (another camera, or
// none plugged in), so the panel still shows what is set.
std::string modeListStr(const std::vector<PhDepthCameraMode> &modes,
                        const PhDepthCameraMode &chosen) {
  std::string list = "\tCamera default";
  for (const PhDepthCameraMode &mode : modes)
    list += "\n" + mode.toString() + "\t" + mode.label();
  if (!chosen.isDefault() && std::ranges::find(modes, chosen) == modes.end())
    list +=
        "\n" + chosen.toString() + "\t" + chosen.label() + " (not available)";
  return list;
}

} // namespace

struct PhDepthCameraResource::Impl {
  PhDepthCameraResource *owner = nullptr;

  mutable std::mutex mutex;
  PhDepthCameraConfig config;
  PhDepthCameraSensors sensors;
  std::string deviceName;
  PhDepthCameraInfo offered; // what the camera last opened said it has

  mutable std::mutex listMutex;
  mutable std::vector<PhDepthCameraInfo> listed;
  mutable Clock::time_point listedAt{};

  PhDepthCameraConfig snapshot() const {
    std::lock_guard<std::mutex> lock(mutex);
    return config;
  }

  template <typename T> T get(T PhDepthCameraConfig::*field) const {
    std::lock_guard<std::mutex> lock(mutex);
    return config.*field;
  }

  // False when nothing changed, so a setter only restarts on a real edit.
  template <typename T> bool assign(T PhDepthCameraConfig::*field, T value) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (config.*field == value)
        return false;
      config.*field = std::move(value);
    }
    owner->restartDriver();
    return true;
  }

  std::vector<PhDepthCameraInfo> cameras() const {
    std::lock_guard<std::mutex> lock(listMutex);
    if (listedAt == Clock::time_point{} ||
        Clock::now() - listedAt >= kListCacheTime) {
      try {
        listed = owner->listCameras();
      } catch (const std::exception &e) {
        PH_LOG_WARN("depth camera: could not enumerate cameras: {}", e.what());
      }
      listedAt = Clock::now();
    }
    return listed;
  }

  // What is known of the camera an asset names, or of the first connected when
  // it names none. An SDK that cannot say until a camera is open has it from
  // the camera this asset last opened.
  PhDepthCameraInfo modesFor(const std::string &serial) const {
    PhDepthCameraInfo info;
    for (const PhDepthCameraInfo &camera : cameras())
      if (serial.empty() || camera.serial == serial) {
        info = camera;
        break;
      }
    std::lock_guard<std::mutex> lock(mutex);
    if (info.depthModes.empty())
      info.depthModes = offered.depthModes;
    if (info.infraredModes.empty())
      info.infraredModes = offered.infraredModes;
    if (info.colorModes.empty())
      info.colorModes = offered.colorModes;
    return info;
  }

  void declareSensors() {
    PhDepthCameraSensors declared;
    std::vector<std::shared_ptr<PhSensor>> list;
    {
      std::lock_guard<std::mutex> lock(mutex);
      // Kept across a redeclaration when still wanted, so a consumer holding
      // one keeps receiving from it.
      const PhDepthCameraSensors &old = sensors;
      if (config.color)
        declared.color =
            old.color ? old.color : std::make_shared<PhCameraSensor>("Color");
      if (config.depth)
        declared.depth =
            old.depth ? old.depth : std::make_shared<PhDepthSensor>("Depth");
      if (config.infrared) {
        declared.infrared1 =
            old.infrared1 ? old.infrared1
                          : std::make_shared<PhCameraSensor>("Infrared 1");
        declared.infrared2 =
            old.infrared2 ? old.infrared2
                          : std::make_shared<PhCameraSensor>("Infrared 2");
      }
      if (config.imu)
        declared.imu = old.imu
                           ? old.imu
                           : std::make_shared<PhImuSensor>("IMU", kImuHistory);
      sensors = declared;
    }
    for (const std::shared_ptr<PhSensor> &sensor :
         {std::static_pointer_cast<PhSensor>(declared.color),
          std::static_pointer_cast<PhSensor>(declared.depth),
          std::static_pointer_cast<PhSensor>(declared.infrared1),
          std::static_pointer_cast<PhSensor>(declared.infrared2),
          std::static_pointer_cast<PhSensor>(declared.imu)})
      if (sensor)
        list.push_back(sensor);
    owner->setSensors(std::move(list));
  }
};

namespace {

// The camera as the device's thread runs it.
class CameraDriver final : public PhDeviceResource::Driver {
public:
  explicit CameraDriver(std::unique_ptr<PhDepthCamera> camera)
      : camera(std::move(camera)) {}

  bool pump(std::chrono::milliseconds budget) override {
    try {
      if (camera->pump(budget))
        last = Clock::now();
    } catch (const std::exception &e) {
      // A frame lost is not the camera lost; silence says that.
      PH_LOG_WARN("depth camera: {} dropped a frame: {}", camera->serial(),
                  e.what());
    }
    return true;
  }
  Clock::time_point lastHeard() const override { return last; }
  bool ended() const override { return camera->ended(); }
  std::string describe() const override {
    return std::format("{} ({})", camera->name(), camera->serial());
  }

  std::unique_ptr<PhDepthCamera> camera;
  // Counted from the start, so one that never sends is started again too.
  Clock::time_point last = Clock::now();
};

} // namespace

PhDepthCameraResource::PhDepthCameraResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->declareSensors();
}

PhDepthCameraResource::~PhDepthCameraResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhDepthCameraResource::openDriver(std::string &why) {
  PhDepthCameraConfig config;
  PhDepthCameraSensors sensors;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    config = _impl->config;
    sensors = _impl->sensors;
  }
  auto camera = openCamera(config, sensors, why);
  if (!camera)
    return nullptr;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->deviceName = camera->name();
    _impl->offered = camera->modes();
  }
  notifyPropertyChanged("deviceName");
  return std::make_unique<CameraDriver>(std::move(camera));
}

void PhDepthCameraResource::applyLiveSettings(Driver &driver) {
  applyLiveCameraSettings(*static_cast<CameraDriver &>(driver).camera);
}

std::chrono::milliseconds PhDepthCameraResource::silenceTimeout() const {
  return kStallTimeout;
}

std::string PhDepthCameraResource::getSerial() const {
  return _impl->get(&PhDepthCameraConfig::serial);
}

void PhDepthCameraResource::setSerial(const std::string &serial) {
  if (_impl->assign(&PhDepthCameraConfig::serial, serial))
    notifyPropertyChanged("serial");
}

std::string PhDepthCameraResource::getDeviceListStr() const {
  std::string list;
  for (const PhDepthCameraInfo &camera : _impl->cameras()) {
    if (!list.empty())
      list += '\n';
    list += camera.serial + "\t" + camera.name + " (" + camera.serial + ")";
  }
  return list;
}

std::string PhDepthCameraResource::getDeviceName() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->deviceName;
}

bool PhDepthCameraResource::getColor() const {
  return _impl->get(&PhDepthCameraConfig::color);
}
void PhDepthCameraResource::setColor(bool enabled) {
  if (_impl->assign(&PhDepthCameraConfig::color, enabled)) {
    _impl->declareSensors();
    notifyPropertyChanged("color");
  }
}

bool PhDepthCameraResource::getDepth() const {
  return _impl->get(&PhDepthCameraConfig::depth);
}
void PhDepthCameraResource::setDepth(bool enabled) {
  if (_impl->assign(&PhDepthCameraConfig::depth, enabled)) {
    _impl->declareSensors();
    notifyPropertyChanged("depth");
  }
}

bool PhDepthCameraResource::getInfrared() const {
  return _impl->get(&PhDepthCameraConfig::infrared);
}
void PhDepthCameraResource::setInfrared(bool enabled) {
  if (_impl->assign(&PhDepthCameraConfig::infrared, enabled)) {
    _impl->declareSensors();
    notifyPropertyChanged("infrared");
  }
}

bool PhDepthCameraResource::getImu() const {
  return _impl->get(&PhDepthCameraConfig::imu);
}
void PhDepthCameraResource::setImu(bool enabled) {
  if (_impl->assign(&PhDepthCameraConfig::imu, enabled)) {
    _impl->declareSensors();
    notifyPropertyChanged("imu");
  }
}

std::string PhDepthCameraResource::getDepthMode() const {
  return _impl->get(&PhDepthCameraConfig::depthMode).toString();
}
void PhDepthCameraResource::setDepthMode(const std::string &mode) {
  if (_impl->assign(&PhDepthCameraConfig::depthMode,
                    PhDepthCameraMode::parse(mode)))
    notifyPropertyChanged("depthMode");
}

std::string PhDepthCameraResource::getColorMode() const {
  return _impl->get(&PhDepthCameraConfig::colorMode).toString();
}
void PhDepthCameraResource::setColorMode(const std::string &mode) {
  if (_impl->assign(&PhDepthCameraConfig::colorMode,
                    PhDepthCameraMode::parse(mode)))
    notifyPropertyChanged("colorMode");
}

std::string PhDepthCameraResource::getDepthModeListStr() const {
  const PhDepthCameraConfig config = _impl->snapshot();
  const PhDepthCameraInfo info = _impl->modesFor(config.serial);
  // With infrared on, only what both can run: they share the imagers.
  std::vector<PhDepthCameraMode> modes = info.depthModes;
  if (config.infrared && !info.infraredModes.empty())
    std::erase_if(modes, [&](const PhDepthCameraMode &mode) {
      return std::ranges::find(info.infraredModes, mode) ==
             info.infraredModes.end();
    });
  return modeListStr(modes, config.depthMode);
}

std::string PhDepthCameraResource::getColorModeListStr() const {
  const PhDepthCameraConfig config = _impl->snapshot();
  return modeListStr(_impl->modesFor(config.serial).colorModes,
                     config.colorMode);
}

bool PhDepthCameraResource::getRegisterColor() const {
  return _impl->get(&PhDepthCameraConfig::registerColor);
}
void PhDepthCameraResource::setRegisterColor(bool enabled) {
  if (_impl->assign(&PhDepthCameraConfig::registerColor, enabled))
    notifyPropertyChanged("registerColor");
}

bool PhDepthCameraResource::getAlignDepthToColor() const {
  return _impl->get(&PhDepthCameraConfig::alignDepthToColor);
}
void PhDepthCameraResource::setAlignDepthToColor(bool enabled) {
  if (_impl->assign(&PhDepthCameraConfig::alignDepthToColor, enabled))
    notifyPropertyChanged("alignDepthToColor");
}

PH_REGISTRATION {
  // No constructor: what can be created is a plugin's camera type.
  PhType<PhDepthCameraResource>("DepthCameraResource")
      .module("Resource")
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .method("getDeviceListStr", &PhDepthCameraResource::getDeviceListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("serial", &PhDepthCameraResource::getSerial,
                &PhDepthCameraResource::setSerial)
      .meta("options_method", "getDeviceListStr")
      .meta(PhMeta::Description,
            "The camera's serial number. Empty takes the first one connected.")
      .readonly_property("deviceName", &PhDepthCameraResource::getDeviceName)
      .meta(PhMeta::Transient, true)
      .property("color", &PhDepthCameraResource::getColor,
                &PhDepthCameraResource::setColor)
      .property("depth", &PhDepthCameraResource::getDepth,
                &PhDepthCameraResource::setDepth)
      .property("infrared", &PhDepthCameraResource::getInfrared,
                &PhDepthCameraResource::setInfrared)
      .property("imu", &PhDepthCameraResource::getImu,
                &PhDepthCameraResource::setImu)
      .method("getDepthModeListStr",
              &PhDepthCameraResource::getDepthModeListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("depthMode", &PhDepthCameraResource::getDepthMode,
                &PhDepthCameraResource::setDepthMode)
      .meta("options_method", "getDepthModeListStr")
      .meta(PhMeta::Description,
            "Depth (and infrared) resolution and frame rate, as the camera "
            "offers them.")
      .method("getColorModeListStr",
              &PhDepthCameraResource::getColorModeListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("colorMode", &PhDepthCameraResource::getColorMode,
                &PhDepthCameraResource::setColorMode)
      .meta("options_method", "getColorModeListStr")
      .meta(PhMeta::Description,
            "Colour resolution and frame rate, as the camera offers them.")
      .property("registerColor", &PhDepthCameraResource::getRegisterColor,
                &PhDepthCameraResource::setRegisterColor)
      .meta(PhMeta::Description,
            "Hand the colour image over on the depth grid, to colour points.")
      .property("alignDepthToColor",
                &PhDepthCameraResource::getAlignDepthToColor,
                &PhDepthCameraResource::setAlignDepthToColor)
      .meta(PhMeta::Description,
            "Resample depth onto the colour grid instead, for overlays in "
            "2D. Costs more, and wins over registerColor when both are on.");
}
