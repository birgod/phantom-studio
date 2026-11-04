#include "PhDepthCameraResource.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <format>
#include <mutex>
#include <stop_token>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

// How long one frame pull blocks before the driver looks at its settings again:
// the bound on how long a settings change waits to apply.
constexpr auto kPollTimeout = std::chrono::milliseconds(100);
// How long a camera that would not start waits before it is tried again: long
// enough not to hammer a USB stack still enumerating it, short enough that
// plugging it back in looks immediate.
constexpr auto kRetryInterval = std::chrono::seconds(1);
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
  uint64_t configRevision = 0;
  uint64_t liveRevision = 0;
  PhDepthCameraSensors sensors;
  std::string deviceName;
  std::string status = "Not in use";
  PhDepthCameraInfo offered; // what the camera last opened said it has

  mutable std::mutex listMutex;
  mutable std::vector<PhDepthCameraInfo> listed;
  mutable Clock::time_point listedAt{};

  std::condition_variable_any wake;
  std::jthread driver;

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
      ++configRevision;
    }
    wake.notify_all();
    return true;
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

  // The driver thread: (re)start the camera when its config changes or it goes
  // away, apply live settings when they change, and pump frames in between.
  void run(std::stop_token stop) {
    std::unique_ptr<PhDepthCamera> camera;
    uint64_t runningRevision = 0;
    uint64_t appliedLive = 0;
    bool failing = false;
    std::string failure;
    auto nextAttempt = Clock::time_point{};
    auto lastFrame = Clock::now();

    auto wait = [&](Clock::duration duration) {
      std::unique_lock<std::mutex> lock(mutex);
      wake.wait_for(lock, stop, duration, [] { return false; });
    };
    auto close = [&] {
      camera.reset();
      owner->setStreaming(false);
    };

    while (!stop.stop_requested()) {
      PhDepthCameraConfig current;
      PhDepthCameraSensors currentSensors;
      uint64_t revision, live;
      {
        std::lock_guard<std::mutex> lock(mutex);
        current = config;
        currentSensors = sensors;
        revision = configRevision;
        live = liveRevision;
      }

      // An edit is tried at once, even while waiting out a failure.
      if (revision != runningRevision) {
        close();
        nextAttempt = {};
      }

      if (camera && camera->ended()) {
        close();
        if (!owner->repeatsWhenEnded()) {
          PH_LOG_INFO("depth camera: played to the end");
          setStatus("Played to the end");
          // Idle until the settings change.
          runningRevision = revision;
          while (!stop.stop_requested()) {
            {
              std::lock_guard<std::mutex> lock(mutex);
              if (configRevision != runningRevision)
                break;
            }
            wait(kPollTimeout);
          }
          continue;
        }
      }

      if (!camera) {
        if (Clock::now() < nextAttempt) {
          wait(kPollTimeout);
          continue;
        }
        std::string why;
        try {
          camera = owner->openCamera(current, currentSensors, why);
        } catch (const std::exception &e) {
          why = e.what();
        }
        runningRevision = revision;
        if (!camera) {
          // Once per reason: a camera that stays unplugged says so once, and a
          // different failure after it is news again.
          if (!failing || why != failure)
            PH_LOG_WARN("depth camera: {} -- retrying every second", why);
          failing = true;
          failure = why;
          setStatus(why);
          nextAttempt = Clock::now() + kRetryInterval;
          continue;
        }
        PH_LOG_INFO("depth camera: streaming {} ({})", camera->name(),
                    camera->serial());
        {
          std::lock_guard<std::mutex> lock(mutex);
          deviceName = camera->name();
          offered = camera->modes();
          status = std::format("{} ({})", camera->name(), camera->serial());
        }
        failing = false;
        appliedLive = 0;
        lastFrame = Clock::now();
        owner->setStreaming(true);
      }

      if (appliedLive != live + 1) {
        owner->applyLiveSettings(*camera);
        appliedLive = live + 1; // 0 is "not yet applied to this camera"
      }

      bool got = false;
      try {
        got = camera->pump(kPollTimeout);
      } catch (const std::exception &e) {
        PH_LOG_WARN("depth camera: {} dropped a frame: {}", camera->serial(),
                    e.what());
      }
      if (got) {
        lastFrame = Clock::now();
      } else if (Clock::now() - lastFrame > kStallTimeout && !camera->ended()) {
        PH_LOG_WARN("depth camera: {} stopped sending frames -- restarting",
                    camera->serial());
        setStatus(std::format("{} stopped sending frames", camera->serial()));
        close();
      }
    }
    close();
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

// Every resource whose driver may be running, for stopAll().
std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhDepthCameraResource::Impl>> g_live;

} // namespace

PhDepthCameraResource::PhDepthCameraResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->declareSensors();
  std::lock_guard<std::mutex> lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhDepthCameraResource::~PhDepthCameraResource() { _impl->stop(); }

void PhDepthCameraResource::stopAll(
    const std::function<bool(PhDepthCameraResource &)> &which) {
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

void PhDepthCameraResource::onEnable() { _impl->start(); }

void PhDepthCameraResource::onDisable() { _impl->stop(); }

void PhDepthCameraResource::stopCamera() { _impl->stop(); }

void PhDepthCameraResource::restartCamera() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    ++_impl->configRevision;
  }
  _impl->wake.notify_all();
}

void PhDepthCameraResource::liveSettingsChanged() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    ++_impl->liveRevision;
  }
  _impl->wake.notify_all();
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

std::string PhDepthCameraResource::getStatus() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->status;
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
      .readonly_property("status", &PhDepthCameraResource::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The camera this asset has, or why it has none.")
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
