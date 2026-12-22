#include "PhAxisCameraResource.hpp"

#include "core/PhString.hpp"
#include <asset/PhAssetMeta.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhHostClock.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhLog.hpp>
#include <device/actuator/PhActuator.hpp>
#include <device/sensor/PhSensors.hpp>
#include <media/PhMediaDecoder.hpp>
#include <reflection/PhReflection.hpp>
#include "PhAxisClient.hpp"
#include "PhAxisMjpeg.hpp"
#include "PhAxisOptics.hpp"
#include "PhAxisSettings.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>
#include <utility>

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
  // The lens's: not part of what is streamed, so changing them does not open
  // the stream again.
  float zoom = 0.0f;
  bool focusAfterZoom = true;
};

using Clock = std::chrono::steady_clock;

// How often the lens is read while the asset is in use, and how long a move
// is waited for before the next request.
constexpr auto kLensReadInterval = std::chrono::seconds(2);
constexpr auto kLensSettleLimit = std::chrono::seconds(15);
constexpr auto kLensPoll = std::chrono::milliseconds(250);

// What the lens is to do next, taken whole by its thread: a newer command for
// the same ring replaces an older one not yet sent.
struct LensCommand {
  std::optional<float> magnification; // absolute, 1 to the longest
  std::optional<float> zoomLevel;     // 0 to 1, made a magnification there
  std::optional<float> focus;
  bool autofocus = false;
  bool read = false;

  bool empty() const {
    return !magnification && !zoomLevel && !focus && !autofocus && !read;
  }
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
    if (PhString::isAsciiAlnum(c) || c == '-' || c == '.' || c == '_' ||
        c == '~') {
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

  // ── The lens ─────────────────────────────────────────────────────────────
  std::shared_ptr<PhLensEncoderSensor> lens =
      std::make_shared<PhLensEncoderSensor>("Lens", 64);
  std::shared_ptr<PhActuator> zoom =
      std::make_shared<PhActuator>(PhActuatorType::Level, "Zoom");
  std::shared_ptr<PhActuator> focus =
      std::make_shared<PhActuator>(PhActuatorType::Level, "Focus");
  std::shared_ptr<PhActuator> autoFocus =
      std::make_shared<PhActuator>(PhActuatorType::Switch, "Auto Focus");

  // What the lens said last (under `mutex`), and whether it has.
  PhAxisOptics optics;
  bool lensKnown = false;
  std::string lensProblem;

  // The lens's thread, started by the first command and kept until the asset
  // is let go: what to do next, and a wait that a command cuts short.
  std::mutex lensMutex;
  std::condition_variable_any lensWake;
  LensCommand pendingLens;
  std::jthread lensThread;
  // While in use the lens is read every few seconds; otherwise only when told.
  std::atomic<bool> inUse{false};

  void commandLens(const std::function<void(LensCommand &)> &change) {
    std::lock_guard lock(lensMutex);
    change(pendingLens);
    if (!lensThread.joinable())
      lensThread =
          std::jthread([this](std::stop_token stop) { runLens(stop); });
    lensWake.notify_all();
  }

  void stopLens() {
    std::jthread thread;
    {
      std::lock_guard lock(lensMutex);
      thread = std::move(lensThread);
    }
    if (thread.joinable()) {
      thread.request_stop();
      thread.join();
    }
  }

  // Waits a moment, unless stopped. False when stopped.
  bool rest(std::stop_token stop, Clock::duration duration) {
    std::unique_lock lock(lensMutex);
    lensWake.wait_for(lock, stop, duration, [] { return false; });
    return !stop.stop_requested();
  }

  // Until the lens stops moving (or it has been too long).
  void settle(std::stop_token stop, PhAxisClient &client, PhAxisOptics &now) {
    const auto until = Clock::now() + kLensSettleLimit;
    std::string ignored;
    do {
      if (!rest(stop, kLensPoll) ||
          !PhAxisOpticsControl::read(client, now, ignored))
        return;
    } while ((now.zoomMoving || now.focusMoving) && Clock::now() < until);
  }

  void publishLens(const PhAxisOptics &now) {
    const float span = now.maxMagnification - 1.0f;
    const float level =
        span > 0.0f ? std::clamp((now.magnification - 1.0f) / span, 0.0f, 1.0f)
                    : 0.0f;
    PhLensEncoderFrame rings;
    rings.stamp.hostTimeNs = PhHostClock::now();
    rings.zoom = level;
    rings.focus = now.focusPosition;
    lens->publish(std::move(rings));
    zoom->setFeedback(level);
    focus->setFeedback(now.focusPosition);
  }

  void runLens(std::stop_token stop) {
    std::unique_ptr<PhAxisClient> client;
    std::string clientFor;
    bool capable = false; // the client has read what the lens can do
    std::string logged;
    auto nextRead = Clock::now();
    while (!stop.stop_requested()) {
      LensCommand command;
      {
        std::unique_lock lock(lensMutex);
        lensWake.wait_until(lock, stop, nextRead,
                            [&] { return !pendingLens.empty(); });
        if (stop.stop_requested())
          return;
        command = std::exchange(pendingLens, LensCommand{});
      }
      Settings s;
      PhAxisOptics now;
      {
        std::lock_guard lock(mutex);
        s = settings;
        now = optics;
      }
      nextRead =
          Clock::now() + (inUse ? Clock::duration(kLensReadInterval)
                                : Clock::duration(std::chrono::hours(1)));
      if (s.host.empty())
        continue;

      const std::string key =
          s.user + "@" + s.host + ":" + std::to_string(s.port);
      if (!client || key != clientFor) {
        client = std::make_unique<PhAxisClient>(s.host, s.port, s.user,
                                                phAxisPassword(s.user, s.host));
        client->setTimeouts(2, 5);
        clientFor = key;
        capable = false;
      }

      std::string error;
      bool read = false;
      if (!capable)
        capable = PhAxisOpticsControl::readCapabilities(*client, now, error);
      if (capable) {
        std::optional<float> magnification = command.magnification;
        if (command.zoomLevel)
          magnification = 1.0f + std::clamp(*command.zoomLevel, 0.0f, 1.0f) *
                                     (now.maxMagnification - 1.0f);
        bool searchFocus = command.autofocus;
        if (magnification && !now.zoom) {
          error = "This camera's lens does not zoom.";
        } else if (magnification) {
          const float to =
              std::clamp(*magnification, 1.0f, now.maxMagnification);
          // Already there (a connection made again): nothing moves, and the
          // focus is not searched for again.
          if (PhAxisOpticsControl::read(*client, now, error) &&
              std::fabs(now.magnification - to) > 0.005f &&
              PhAxisOpticsControl::setMagnification(*client, to, error)) {
            settle(stop, *client, now);
            searchFocus = searchFocus || s.focusAfterZoom;
          }
        }
        if ((command.focus || searchFocus) && !now.focus && error.empty())
          error = "This camera's lens does not focus.";
        if (command.focus && error.empty() &&
            PhAxisOpticsControl::setFocus(*client, *command.focus, error))
          settle(stop, *client, now);
        if (searchFocus && error.empty() &&
            PhAxisOpticsControl::autofocus(*client, error))
          settle(stop, *client, now);
        std::string readError;
        read = PhAxisOpticsControl::read(*client, now, readError);
        if (error.empty())
          error = readError;
      } else {
        // Asked again with the next command or read.
        client.reset();
      }

      {
        std::lock_guard lock(mutex);
        if (capable)
          optics = now;
        lensKnown = lensKnown || read;
        lensProblem = error;
      }
      if (read)
        publishLens(now);
      if (!error.empty() && error != logged)
        PH_LOG_WARN("AXIS lens at {}: {}", s.host, error);
      logged = error;
    }
  }

  // ── The picture ──────────────────────────────────────────────────────────
  PhStatus &statusReporter() const { return owner->statusReporter(); }

  // Until stopped, a setting changes, or `seconds` pass.
  void pause(std::stop_token stop, double seconds) {
    owner->waitWorker(stop, std::chrono::milliseconds(
                                static_cast<int64_t>(seconds * 1000.0)));
  }

  void publish(std::string_view jpeg, float fov) {
    auto image = std::make_shared<PhImage>();
    if (!PhDecodeImage(reinterpret_cast<const uint8_t *>(jpeg.data()),
                       jpeg.size(), *image))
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
    statusReporter().info("Opening " + name + "'s H.264 at " + s.host + ":" +
                          std::to_string(s.rtspPort) + "...");
    if (!decoder.open(rtspUrlOf(s, phAxisPassword(s.user, s.host)), true,
                      false)) {
      statusReporter().error("The camera's RTSP stream does not open: " +
                             decoder.lastError());
      owner->setStreaming(false);
      pause(stop, 2.0);
      return;
    }
    statusReporter().ok("Receiving H.264 from " + name + " at " + s.host + ".");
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
    statusReporter().warning("The RTSP stream from " + s.host +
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
        statusReporter().info("Set the camera's host.");
        pause(stop, 1.0);
        continue;
      }
      PhAxisClient client(s.host, s.port, s.user,
                          phAxisPassword(s.user, s.host));
      // Short, so a camera gone quiet is noticed, and stopping is not held up
      // by a read that waits.
      client.setTimeouts(2, 3);
      statusReporter().info("Connecting to " + s.host + "...");
      const auto info = client.deviceInfo();
      if (!info) {
        statusReporter().error(!client.problem().empty()
                                   ? client.problem()
                                   : "The camera at " + s.host +
                                         " does not answer.");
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
      // The framing kept with the asset, on every connection: a camera
      // replaced or reset is put back. Where it already is, nothing moves.
      if (s.zoom > 0.0f)
        commandLens([&](LensCommand &c) {
          c.magnification = s.zoom;
          c.zoomLevel.reset();
        });

      const std::string name =
          info->model.empty() ? std::string("the camera") : info->model;
      if (s.stream == PhAxisStream::H264) {
        receiveH264(stop, s, made, name);
        continue;
      }

      PhAxisMjpegParser parser(
          [&](std::string_view jpeg) { publish(jpeg, s.horizontalFov); });
      statusReporter().ok("Receiving Motion JPEG from " + name + " at " +
                          s.host + ".");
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
        statusReporter().error(client.problem().empty()
                                   ? "The camera refused the user and password."
                                   : client.problem());
      else if (answered == 0 || answered == 200)
        statusReporter().warning("The connection to " + s.host +
                                 " dropped; trying again.");
      else
        statusReporter().error(
            "The camera answered the picture's request with HTTP " +
            std::to_string(answered) + ".");
      pause(stop, 1.0);
    }
  }
};

PhAxisCameraResource::PhAxisCameraResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->color, _impl->lens});
  setActuators({_impl->zoom, _impl->focus, _impl->autoFocus});
  Impl *impl = _impl.get();
  impl->zoom->setHandler([impl](float level) {
    impl->commandLens([&](LensCommand &c) {
      c.zoomLevel = level;
      c.magnification.reset();
    });
  });
  impl->focus->setHandler([impl](float position) {
    impl->commandLens([&](LensCommand &c) { c.focus = position; });
  });
  impl->autoFocus->setHandler([impl](float on) {
    if (on > 0.5f)
      impl->commandLens([](LensCommand &c) { c.autofocus = true; });
  });
}

PhAxisCameraResource::~PhAxisCameraResource() {
  stopWorker();
  _impl->stopLens();
}

void PhAxisCameraResource::onEnable() {
  _impl->frames = 0;
  _impl->inUse = true;
  startWorker("PhAxisCamera",
              [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
  // Where the lens is, read now and every few seconds while in use.
  _impl->commandLens([](LensCommand &c) { c.read = true; });
  PhDeviceResource::onEnable();
}

void PhAxisCameraResource::onDisable() {
  _impl->inUse = false;
  stopWorker();
  _impl->stopLens();
  setStreaming(false);
  // What it was told is not what it is doing when it is next used.
  for (const auto &actuator : actuators())
    actuator->reset();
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
PH_AXIS_SETTING(int, port, setPort, port, "port", std::clamp(value, 1, 65535))
PH_AXIS_SETTING(PhAxisStream, stream, setStream, stream, "stream", value)
PH_AXIS_SETTING(int, rtspPort, setRtspPort, rtspPort, "rtspPort",
                std::clamp(value, 1, 65535))
PH_AXIS_SETTING(int, frameRate, setFrameRate, fps, "frameRate",
                std::clamp(value, 0, 60))
PH_AXIS_SETTING(int, compression, setCompression, compression, "compression",
                std::clamp(value, -1, 100))
PH_AXIS_SETTING(int, channel, setChannel, channel, "channel",
                std::max(value, 1))
PH_AXIS_SETTING(float, horizontalFov, setHorizontalFov, horizontalFov,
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
PH_AXIS_TEXT(host, setHost, host, "host")
PH_AXIS_TEXT(user, setUser, user, "user")
PH_AXIS_TEXT(resolution, setResolution, resolution, "resolution")
#undef PH_AXIS_TEXT

float PhAxisCameraResource::zoom() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->settings.zoom;
}
void PhAxisCameraResource::setZoom(float magnification) {
  // Below 1 is no magnification a lens has: 0 (leave it) or 1 (its widest).
  magnification = magnification <= 0.0f ? 0.0f : std::max(magnification, 1.0f);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->settings.zoom == magnification)
      return;
    _impl->settings.zoom = magnification;
  }
  // Only while in use: loading the asset moves nothing; the next connection
  // applies it.
  if (magnification > 0.0f && _impl->inUse)
    _impl->commandLens([&](LensCommand &c) {
      c.magnification = magnification;
      c.zoomLevel.reset();
    });
  notifyPropertyChanged("zoom");
}

bool PhAxisCameraResource::focusAfterZoom() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->settings.focusAfterZoom;
}
void PhAxisCameraResource::setFocusAfterZoom(bool focus) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->settings.focusAfterZoom == focus)
      return;
    _impl->settings.focusAfterZoom = focus;
  }
  notifyPropertyChanged("focusAfterZoom");
}

void PhAxisCameraResource::autofocus() {
  _impl->commandLens([](LensCommand &c) { c.autofocus = true; });
}

float PhAxisCameraResource::maxZoom() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lensKnown ? _impl->optics.maxMagnification : 0.0f;
}
float PhAxisCameraResource::currentZoom() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lensKnown ? _impl->optics.magnification : 0.0f;
}
float PhAxisCameraResource::currentFocus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lensKnown ? _impl->optics.focusPosition : -1.0f;
}
std::string PhAxisCameraResource::lensProblem() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lensProblem;
}

std::string PhAxisCameraResource::model() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->model;
}
std::string PhAxisCameraResource::firmware() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->firmware;
}
std::string PhAxisCameraResource::serial() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->serial;
}
uint64_t PhAxisCameraResource::frameCount() const { return _impl->frames; }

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
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "device-cctv")
      .typeMeta(PhMeta::AssetColor, "#ffcc33")
      // A picture to preview live, and so a source for a Media Player.
      .typeMeta(PhMeta::AssetPreview, "media")
      .property("host", &PhAxisCameraResource::host,
                &PhAxisCameraResource::setHost)
      .meta(PhMeta::Description,
            "The camera's address (\"10.10.10.2\") or host name.")
      .property("port", &PhAxisCameraResource::port,
                &PhAxisCameraResource::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .property("user", &PhAxisCameraResource::user,
                &PhAxisCameraResource::setUser)
      .meta(PhMeta::Description,
            "The camera's user. Its password is in the AXIS settings under "
            "\"user@host\" (or \"host\"), never in the project.")
      .property("stream", &PhAxisCameraResource::stream,
                &PhAxisCameraResource::setStream)
      .meta(PhMeta::Description,
            "MJPEG: Motion JPEG over HTTP, each picture whole. H264: H.264 "
            "over RTSP, a tenth of the bytes, decoded here (on the GPU where "
            "it can be) -- for 1080p from several cameras over Wi-Fi.")
      .property("rtspPort", &PhAxisCameraResource::rtspPort,
                &PhAxisCameraResource::setRtspPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "The camera's RTSP port, for H264: 554 unless changed on it.")
      .property("resolution", &PhAxisCameraResource::resolution,
                &PhAxisCameraResource::setResolution)
      .meta(PhMeta::Description,
            "\"1920x1080\", as the camera lists them; empty is its default.")
      .property("frameRate", &PhAxisCameraResource::frameRate,
                &PhAxisCameraResource::setFrameRate)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 60)
      .meta(PhMeta::Description,
            "Pictures a second asked of the camera; 0 is as many as it "
            "sends.")
      .property("compression", &PhAxisCameraResource::compression,
                &PhAxisCameraResource::setCompression)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description,
            "JPEG compression, 0 (best) to 100 (smallest); -1 is the "
            "camera's. Higher sends less over the network.")
      .property("channel", &PhAxisCameraResource::channel,
                &PhAxisCameraResource::setChannel)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Which video source, for a camera with several; 1 otherwise.")
      .property("horizontalFov", &PhAxisCameraResource::horizontalFov,
                &PhAxisCameraResource::setHorizontalFov)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Horizontal field of view in degrees, from the data sheet at the "
            "zoom set: the frames' intrinsics.")
      .property("zoom", &PhAxisCameraResource::zoom,
                &PhAxisCameraResource::setZoom)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Decimals, 2)
      .meta(PhMeta::Description,
            "For a motorised lens: the magnification to put it at, 1 (its "
            "widest) to Max Zoom, whenever the camera is connected -- the "
            "framing, kept with the project. 0 leaves the lens where it is.")
      .property("focusAfterZoom", &PhAxisCameraResource::focusAfterZoom,
                &PhAxisCameraResource::setFocusAfterZoom)
      .meta(PhMeta::Description,
            "Search for the focus once the zoom has moved.")
      .method("autofocus", &PhAxisCameraResource::autofocus)
      .meta(PhMeta::AssetAction, "Autofocus")
      .meta(PhMeta::Description,
            "Has the camera search for the focus now (a motorised lens).")
      .readOnlyProperty("maxZoom", &PhAxisCameraResource::maxZoom)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The lens's longest magnification, once read; 0 until then.")
      .readOnlyProperty("currentZoom", &PhAxisCameraResource::currentZoom)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The magnification the lens is at, read every two seconds while "
            "in use.")
      .readOnlyProperty("currentFocus", &PhAxisCameraResource::currentFocus)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The focus, 0 to 1 as the camera counts it; -1 until read.")
      .readOnlyProperty("lensProblem", &PhAxisCameraResource::lensProblem)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Why the last lens request did not go through; empty when it "
            "did.")
      .readOnlyProperty("model", &PhAxisCameraResource::model)
      .readOnlyProperty("firmware", &PhAxisCameraResource::firmware)
      .meta(PhMeta::Description, "AXIS OS version, as the camera reports it.")
      .readOnlyProperty("serial", &PhAxisCameraResource::serial)
      .readOnlyProperty("frameCount", &PhAxisCameraResource::frameCount);
}
