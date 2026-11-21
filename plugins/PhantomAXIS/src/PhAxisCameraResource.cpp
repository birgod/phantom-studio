#include "PhAxisCameraResource.hpp"

#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhLog.hpp>
#include <device/sensor/PhSensors.hpp>
#include <media/PhMediaDecoder.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhAxisClient.hpp"
#include "PhAxisMjpeg.hpp"
#include "PhAxisSettings.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <numbers>

namespace {

struct Settings {
  std::string host;
  int port = 80;
  std::string user = "root";
  PhAxisStream stream = PhAxisStream::Mjpeg;
  int rtspPort = 554;
  std::string resolution = "1920x1080";
  int fps = 15;
  int compression = -1;
  int channel = 1;
  float horizontalFov = 90.0f;
};

// video.cgi and media.amp take the same parameters.
std::string videoUriOf(const Settings &s) {
  std::string uri = s.stream == PhAxisStream::H264
                        ? "/axis-media/media.amp?videocodec=h264&camera="
                        : "/axis-cgi/mjpg/video.cgi?camera=";
  uri += std::to_string(std::max(s.channel, 1));
  if (!s.resolution.empty())
    uri += "&resolution=" + s.resolution;
  if (s.fps > 0)
    uri += "&fps=" + std::to_string(s.fps);
  if (s.compression >= 0)
    uri += "&compression=" + std::to_string(std::min(s.compression, 100));
  return uri;
}

// For a user or password in a URL (RFC 3986's unreserved left as they are).
std::string urlEncoded(const std::string &text) {
  std::string out;
  for (const char ch : text) {
    const auto c = static_cast<unsigned char>(ch);
    if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
      out += static_cast<char>(c);
    } else {
      static constexpr char kHex[] = "0123456789ABCDEF";
      out += '%';
      out += kHex[c >> 4];
      out += kHex[c & 15];
    }
  }
  return out;
}

// The RTSP URL, the user and password in it: the decoder takes them out and
// answers the camera's challenge with them (libavbridge's Media Foundation
// network source). Never logged as it is.
std::string rtspUrlOf(const Settings &s, const std::string &password) {
  std::string url = "rtsp://";
  if (!s.user.empty())
    url += urlEncoded(s.user) + ":" + urlEncoded(password) + "@";
  return url + s.host + ":" + std::to_string(s.rtspPort) + videoUriOf(s);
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
  const float half =
      0.5f * std::clamp(fov, 1.0f, 179.0f) * std::numbers::pi_v<float> / 180.0f;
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
  std::atomic<uint64_t> frames{0};
  // Bumped by every setting: the capture lets its connection go and makes a
  // new one with what is set now.
  std::atomic<uint64_t> generation{0};

  PhStatus &status() const { return owner->status(); }

  // Until stopped, a setting changes, or `seconds` pass.
  void pause(std::stop_token stop, double seconds) {
    owner->waitWorker(stop, std::chrono::milliseconds(
                                static_cast<int64_t>(seconds * 1000.0)));
  }

  void publish(std::string_view jpeg, float fov) {
    auto image = std::make_shared<PhImage>();
    if (!image->load(reinterpret_cast<const uint8_t *>(jpeg.data()),
                     jpeg.size()))
      return;
    publish(std::move(image), fov);
  }

  void publish(std::shared_ptr<PhImage> image, float fov) {
    // As the decoder gives it (RGB8 from a JPEG, RGBA8 from H.264); only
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

  // H.264 over RTSP until it ends, is stopped, or a setting changes; then a
  // pause before the next try, unless it was a setting.
  void receiveH264(std::stop_token stop, const Settings &s, uint64_t made,
                   const std::string &name) {
    PhMediaDecoder decoder;
    status().info("Opening " + name + "'s H.264 at " + s.host + ":" +
                  std::to_string(s.rtspPort) + "...");
    if (!decoder.open(rtspUrlOf(s, passwordFor(s.user, s.host)), true, false)) {
      status().error("The camera's RTSP stream does not open: " +
                     decoder.lastError());
      owner->setStreaming(false);
      pause(stop, 2.0);
      return;
    }
    status().ok("Receiving H.264 from " + name + " at " + s.host + ".");
    while (!stop.stop_requested() && generation == made) {
      auto picture = decoder.readVideoFrame();
      if (!picture)
        break;
      publish(std::move(picture), s.horizontalFov);
    }
    decoder.close();
    owner->setStreaming(false);
    if (stop.stop_requested() || generation != made)
      return;
    status().warning("The RTSP stream from " + s.host +
                     " ended; trying again.");
    pause(stop, 1.0);
  }

  void run(std::stop_token stop) {
    while (!stop.stop_requested()) {
      Settings s;
      uint64_t made = 0;
      {
        std::lock_guard lock(mutex);
        s = settings;
        made = generation;
      }
      if (s.host.empty()) {
        status().info("Set the camera's host.");
        pause(stop, 1.0);
        continue;
      }
      PhAxisClient client(s.host, s.port, s.user, passwordFor(s.user, s.host));
      // Short, so a camera gone quiet is noticed, and stopping is not held up
      // by a read that waits.
      client.setTimeouts(2, 3);
      status().info("Connecting to " + s.host + "...");
      const auto info = client.deviceInfo();
      if (!info) {
        status().error(!client.problem().empty()
                           ? client.problem()
                           : "The camera at " + s.host + " does not answer.");
        owner->setStreaming(false);
        pause(stop, 2.0);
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

      const std::string name =
          info->model.empty() ? std::string("the camera") : info->model;
      if (s.stream == PhAxisStream::H264) {
        receiveH264(stop, s, made, name);
        continue;
      }

      PhAxisMjpegParser parser(
          [&](std::string_view jpeg) { publish(jpeg, s.horizontalFov); });
      status().ok("Receiving Motion JPEG from " + name + " at " + s.host + ".");
      const int answered =
          client.stream(videoUriOf(s), [&](const char *data, size_t size) {
            if (stop.stop_requested() || generation != made)
              return false;
            parser.feed(data, size);
            return true;
          });
      owner->setStreaming(false);
      if (stop.stop_requested())
        break;
      if (generation != made)
        continue; // new settings: at once
      if (answered == 401)
        status().error(client.problem().empty()
                           ? "The camera refused the user and password."
                           : client.problem());
      else if (answered == 0 || answered == 200)
        status().warning("The connection to " + s.host +
                         " dropped; trying again.");
      else
        status().error("The camera answered the picture's request with HTTP " +
                       std::to_string(answered) + ".");
      pause(stop, 1.0);
    }
  }
};

PhAxisCameraResource::PhAxisCameraResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->color});
}

PhAxisCameraResource::~PhAxisCameraResource() { stopWorker(); }

void PhAxisCameraResource::onEnable() {
  _impl->frames = 0;
  startWorker("PhAxisCamera",
              [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
  PhDeviceResource::onEnable();
}

void PhAxisCameraResource::onDisable() {
  stopWorker();
  setStreaming(false);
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
    wakeWorker();                                                              \
    notifyPropertyChanged(name);                                               \
  }
PH_AXIS_SETTING(int, getPort, setPort, port, "port",
                std::clamp(value, 1, 65535))
PH_AXIS_SETTING(PhAxisStream, getStream, setStream, stream, "stream", value)
PH_AXIS_SETTING(int, getRtspPort, setRtspPort, rtspPort, "rtspPort",
                std::clamp(value, 1, 65535))
PH_AXIS_SETTING(int, getFrameRate, setFrameRate, fps, "frameRate",
                std::clamp(value, 0, 60))
PH_AXIS_SETTING(int, getCompression, setCompression, compression, "compression",
                std::clamp(value, -1, 100))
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
    wakeWorker();                                                              \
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
uint64_t PhAxisCameraResource::getFrameCount() const { return _impl->frames; }

std::string PhAxisCameraResource::videoUri() const {
  std::lock_guard lock(_impl->mutex);
  return videoUriOf(_impl->settings);
}

PH_REGISTRATION {
  PhEnum<PhAxisStream>("AxisStream")
      .module("AXIS")
      .value("MJPEG", PhAxisStream::Mjpeg)
      .value("H264", PhAxisStream::H264);

  PhType<PhAxisCameraResource>("AxisCameraResource")
      .module("AXIS")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "device-cctv")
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
      .property("stream", &PhAxisCameraResource::getStream,
                &PhAxisCameraResource::setStream)
      .meta(PhMeta::Description,
            "MJPEG: Motion JPEG over HTTP, each picture whole. H264: H.264 "
            "over RTSP, a tenth of the bytes, decoded here (on the GPU where "
            "it can be) -- for 1080p from several cameras over Wi-Fi.")
      .property("rtspPort", &PhAxisCameraResource::getRtspPort,
                &PhAxisCameraResource::setRtspPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "The camera's RTSP port, for H264: 554 unless changed on it.")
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
      .readonly_property("frameCount", &PhAxisCameraResource::getFrameCount);
}
