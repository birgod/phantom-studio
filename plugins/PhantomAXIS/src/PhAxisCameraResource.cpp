#include "PhAxisCameraResource.hpp"
#include "PhAxisClient.hpp"
#include "PhAxisMjpeg.hpp"
#include "PhAxisSettings.hpp"
#include <PhImage.hpp>
#include <PhImageOps.hpp>
#include <PhLog.hpp>
#include <PhReflection.hpp>
#include <PhSensors.hpp>
#include <PhSettingsServer.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <numbers>
#include <set>
#include <thread>

namespace {

struct Settings {
  std::string host;
  int port = 80;
  std::string user = "root";
  std::string resolution = "1920x1080";
  int fps = 15;
  int compression = -1;
  int channel = 1;
  float horizontalFov = 90.0f;
};

std::string videoUriOf(const Settings &s) {
  std::string uri = "/axis-cgi/mjpg/video.cgi?camera=" +
                    std::to_string(std::max(s.channel, 1));
  if (!s.resolution.empty())
    uri += "&resolution=" + s.resolution;
  if (s.fps > 0)
    uri += "&fps=" + std::to_string(s.fps);
  if (s.compression >= 0)
    uri += "&compression=" + std::to_string(std::min(s.compression, 100));
  return uri;
}

std::string passwordFor(const std::string &user, const std::string &host) {
  if (const auto *settings = PhSettingsServer::section<PhAxisSettings>()) {
    for (const std::string &key : {user + "@" + host, host})
      if (const auto it = settings->passwords.find(key);
          it != settings->passwords.end())
        return it->second;
  }
  const char *env = std::getenv("PHANTOM_AXIS_PASSWORD");
  return env ? env : std::string();
}

PhCameraIntrinsics intrinsicsOf(int width, int height, float fov) {
  PhCameraIntrinsics k;
  k.width = width;
  k.height = height;
  const float half = 0.5f * std::clamp(fov, 1.0f, 179.0f) *
                     std::numbers::pi_v<float> / 180.0f;
  k.fx = 0.5f * static_cast<float>(width) / std::tan(half);
  k.fy = k.fx;
  k.cx = 0.5f * static_cast<float>(width - 1);
  k.cy = 0.5f * static_cast<float>(height - 1);
  return k;
}

} // namespace

struct PhAxisCameraResource::Impl {
  PhAxisCameraResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");

  mutable std::mutex mutex;
  Settings settings;
  std::string model, firmware, serial;
  std::string status = "Not in use.";
  std::atomic<uint64_t> frames{0};
  // Bumped by every setting: the capture lets its connection go and makes a
  // new one with what is set now.
  std::atomic<uint64_t> generation{0};

  std::thread thread;
  std::atomic<bool> running{false};
  std::condition_variable wake;

  void setStatus(std::string text) {
    std::lock_guard lock(mutex);
    status = std::move(text);
  }

  // Until stopped, or `seconds` pass.
  void pause(double seconds) {
    std::unique_lock lock(mutex);
    wake.wait_for(lock, std::chrono::duration<double>(seconds),
                  [&] { return !running.load(); });
  }

  void publish(std::string_view jpeg, float fov) {
    auto image = std::make_shared<PhImage>();
    if (!image->load(reinterpret_cast<const uint8_t *>(jpeg.data()),
                     jpeg.size()))
      return;
    // As the decoder gives it (RGB8, what a colour camera frame is); only
    // something else is converted.
    const PhPixelFormat format = image->format();
    std::shared_ptr<const PhImage> picture =
        format == PhPixelFormat::RGB8 || format == PhPixelFormat::RGBA8
            ? std::shared_ptr<const PhImage>(std::move(image))
            : PhImageOps::convert(*image, PhPixelFormat::RGB8);
    if (!picture)
      return;
    PhCameraFrame frame;
    frame.stamp.sequence = ++frames;
    frame.intrinsics = intrinsicsOf(picture->width(), picture->height(), fov);
    frame.image = std::move(picture);
    color->publish(std::move(frame));
    owner->setStreaming(true);
  }

  void run() {
    while (running) {
      Settings s;
      uint64_t made = 0;
      {
        std::lock_guard lock(mutex);
        s = settings;
        made = generation;
      }
      if (s.host.empty()) {
        setStatus("Set the camera's host.");
        pause(1.0);
        continue;
      }
      PhAxisClient client(s.host, s.port, s.user, passwordFor(s.user, s.host));
      // Short, so a camera gone quiet is noticed, and stopping is not held up
      // by a read that waits.
      client.setTimeouts(2, 3);
      setStatus("Connecting to " + s.host + "...");
      const auto info = client.deviceInfo();
      if (!info) {
        setStatus(!client.problem().empty()
                      ? client.problem()
                      : "The camera at " + s.host + " does not answer.");
        owner->setStreaming(false);
        pause(2.0);
        continue;
      }
      {
        std::lock_guard lock(mutex);
        const bool changed = model != info->model || firmware != info->firmware;
        model = info->model;
        firmware = info->firmware;
        serial = info->serial;
        if (changed)
          PH_LOG_INFO("AXIS {} at {}: AXIS OS {}", info->model, s.host,
                      info->firmware);
      }

      PhAxisMjpegParser parser(
          [&](std::string_view jpeg) { publish(jpeg, s.horizontalFov); });
      setStatus("Receiving from " +
                (info->model.empty() ? std::string("the camera") : info->model) +
                " at " + s.host + ".");
      const int answered =
          client.stream(videoUriOf(s), [&](const char *data, size_t size) {
            if (!running || generation != made)
              return false;
            parser.feed(data, size);
            return true;
          });
      owner->setStreaming(false);
      if (!running)
        break;
      if (generation != made)
        continue; // new settings: at once
      if (answered == 401)
        setStatus(client.problem().empty()
                      ? "The camera refused the user and password."
                      : client.problem());
      else if (answered == 0 || answered == 200)
        setStatus("The connection to " + s.host + " dropped; trying again.");
      else
        setStatus("The camera answered the picture's request with HTTP " +
                  std::to_string(answered) + ".");
      pause(1.0);
    }
  }

  void start();
  void stop();
};

namespace {

// Running captures, for the plugin's unload.
std::mutex gRunningMutex;
std::set<PhAxisCameraResource::Impl *> gRunning;

} // namespace

void PhAxisCameraResource::Impl::start() {
  if (running)
    return;
  running = true;
  frames = 0;
  thread = std::thread([this] { run(); });
  std::lock_guard lock(gRunningMutex);
  gRunning.insert(this);
}

void PhAxisCameraResource::Impl::stop() {
  {
    std::lock_guard lock(gRunningMutex);
    gRunning.erase(this);
  }
  if (!running && !thread.joinable())
    return;
  {
    std::lock_guard lock(mutex);
    running = false;
  }
  wake.notify_all();
  if (thread.joinable())
    thread.join();
  owner->setStreaming(false);
  setStatus("Not in use.");
}

PhAxisCameraResource::PhAxisCameraResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->color});
}

PhAxisCameraResource::~PhAxisCameraResource() { _impl->stop(); }

void PhAxisCameraResource::stopAll() {
  std::vector<Impl *> running;
  {
    std::lock_guard lock(gRunningMutex);
    running.assign(gRunning.begin(), gRunning.end());
  }
  for (Impl *impl : running)
    impl->stop();
}

void PhAxisCameraResource::onEnable() {
  _impl->start();
  PhDeviceResource::onEnable();
}

void PhAxisCameraResource::onDisable() {
  _impl->stop();
  PhDeviceResource::onDisable();
}

#define PH_AXIS_SETTING(Type, Getter, Setter, member, name, limit)             \
  Type PhAxisCameraResource::Getter() const {                                  \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.member;                                             \
  }                                                                            \
  void PhAxisCameraResource::Setter(Type value) {                              \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      value = limit;                                                           \
      if (_impl->settings.member == value)                                     \
        return;                                                                \
      _impl->settings.member = value;                                          \
    }                                                                          \
    ++_impl->generation;                                                       \
    notifyPropertyChanged(name);                                               \
  }
PH_AXIS_SETTING(int, getPort, setPort, port, "port",
                std::clamp(value, 1, 65535))
PH_AXIS_SETTING(int, getFrameRate, setFrameRate, fps, "frameRate",
                std::clamp(value, 0, 60))
PH_AXIS_SETTING(int, getCompression, setCompression, compression,
                "compression", std::clamp(value, -1, 100))
PH_AXIS_SETTING(int, getChannel, setChannel, channel, "channel",
                std::max(value, 1))
PH_AXIS_SETTING(float, getHorizontalFov, setHorizontalFov, horizontalFov,
                "horizontalFov", std::clamp(value, 1.0f, 179.0f))
#undef PH_AXIS_SETTING

#define PH_AXIS_TEXT(Getter, Setter, member, name)                             \
  std::string PhAxisCameraResource::Getter() const {                           \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.member;                                             \
  }                                                                            \
  void PhAxisCameraResource::Setter(const std::string &value) {                \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.member == value)                                     \
        return;                                                                \
      _impl->settings.member = value;                                          \
    }                                                                          \
    ++_impl->generation;                                                       \
    notifyPropertyChanged(name);                                               \
  }
PH_AXIS_TEXT(getHost, setHost, host, "host")
PH_AXIS_TEXT(getUser, setUser, user, "user")
PH_AXIS_TEXT(getResolution, setResolution, resolution, "resolution")
#undef PH_AXIS_TEXT

std::string PhAxisCameraResource::getModel() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model;
}
std::string PhAxisCameraResource::getFirmware() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->firmware;
}
std::string PhAxisCameraResource::getSerial() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->serial;
}
std::string PhAxisCameraResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}
uint64_t PhAxisCameraResource::getFrameCount() const { return _impl->frames; }

std::string PhAxisCameraResource::videoUri() const {
  std::lock_guard lock(_impl->mutex);
  return videoUriOf(_impl->settings);
}

PH_REGISTRATION {
  PhType<PhAxisCameraResource>("AxisCameraResource")
      .module("AXIS")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "cctv")
      .type_meta(PhMeta::AssetColor, "#ffcc33")
      // A picture to preview live, and so a source for a Media Player.
      .type_meta(PhMeta::AssetPreview, "media")
      .property("host", &PhAxisCameraResource::getHost,
                &PhAxisCameraResource::setHost)
      .meta(PhMeta::Description,
            "The camera's address (\"10.10.10.2\") or host name.")
      .property("port", &PhAxisCameraResource::getPort,
                &PhAxisCameraResource::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .property("user", &PhAxisCameraResource::getUser,
                &PhAxisCameraResource::setUser)
      .meta(PhMeta::Description,
            "The camera's user. Its password is in the AXIS settings under "
            "\"user@host\" (or \"host\"), never in the project.")
      .property("resolution", &PhAxisCameraResource::getResolution,
                &PhAxisCameraResource::setResolution)
      .meta(PhMeta::Description,
            "\"1920x1080\", as the camera lists them; empty is its default.")
      .property("frameRate", &PhAxisCameraResource::getFrameRate,
                &PhAxisCameraResource::setFrameRate)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 60)
      .meta(PhMeta::Description,
            "Pictures a second asked of the camera; 0 is as many as it "
            "sends.")
      .property("compression", &PhAxisCameraResource::getCompression,
                &PhAxisCameraResource::setCompression)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description,
            "JPEG compression, 0 (best) to 100 (smallest); -1 is the "
            "camera's. Higher sends less over the network.")
      .property("channel", &PhAxisCameraResource::getChannel,
                &PhAxisCameraResource::setChannel)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Which video source, for a camera with several; 1 otherwise.")
      .property("horizontalFov", &PhAxisCameraResource::getHorizontalFov,
                &PhAxisCameraResource::setHorizontalFov)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Horizontal field of view in degrees, from the data sheet at the "
            "zoom set: the frames' intrinsics.")
      .readonly_property("model", &PhAxisCameraResource::getModel)
      .readonly_property("firmware", &PhAxisCameraResource::getFirmware)
      .meta(PhMeta::Description, "AXIS OS version, as the camera reports it.")
      .readonly_property("serial", &PhAxisCameraResource::getSerial)
      .readonly_property("status", &PhAxisCameraResource::getStatus)
      .readonly_property("frameCount", &PhAxisCameraResource::getFrameCount);
}
