#include "PhOrbbecDeviceResource.hpp"
#include "PhDepthCamera.hpp"
#include <PhFilePath.hpp>
#include <PhImage.hpp>
#include <PhLog.hpp>
#include <PhReflection.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>

#include <libobsensor/ObSensor.hpp>

namespace {

using Clock = std::chrono::steady_clock;

// How long one frame pull blocks before the driver looks at its settings
// again: the bound on how long a settings change waits to apply.
constexpr uint32_t kPollTimeoutMs = 100;
// How long a camera that would not start waits before it is tried again: long
// enough not to hammer a USB stack still enumerating it, short enough that
// plugging it back in looks immediate.
constexpr auto kRetryInterval = std::chrono::seconds(1);
// A streaming camera silent for this long has gone (unplugged, or the link
// reset), and is started again from scratch.
constexpr auto kStallTimeout = std::chrono::seconds(3);
// IMU samples kept on the sensor: about a second at 500 Hz.
constexpr size_t kImuHistory = 512;
// A network camera's control port, as Orbbec ships them.
constexpr uint16_t kNetworkPort = 8090;

// One stream profile: a size and a rate. All zero is the camera's own choice,
// which is also what the SDK reads zeros as (OB_WIDTH_ANY ...).
struct Mode {
  int width = 0;
  int height = 0;
  int fps = 0;

  bool isDefault() const { return width == 0 && height == 0 && fps == 0; }

  // "640x576@30", the form a scene stores; empty for the default.
  std::string toString() const {
    if (isDefault())
      return {};
    return std::to_string(width) + "x" + std::to_string(height) + "@" +
           std::to_string(fps);
  }

  // Anything that does not read as a mode is the default.
  static Mode parse(const std::string &text) {
    Mode mode;
    char x = 0, at = 0;
    std::istringstream in(text);
    if (!(in >> mode.width >> x >> mode.height >> at >> mode.fps) || x != 'x' ||
        at != '@' || mode.width <= 0 || mode.height <= 0 || mode.fps <= 0)
      return {};
    return mode;
  }

  std::string label() const {
    return std::to_string(width) + " x " + std::to_string(height) + "  " +
           std::to_string(fps) + " fps";
  }

  bool operator==(const Mode &) const = default;
  // Biggest first, then fastest: the order the dropdown lists them in.
  bool operator<(const Mode &other) const {
    const long long area = 1LL * width * height;
    const long long otherArea = 1LL * other.width * other.height;
    if (area != otherArea)
      return area > otherArea;
    if (width != other.width)
      return width > other.width;
    return fps > other.fps;
  }
};

// What a driver is started with. A change restarts the stream.
struct Config {
  PhOrbbecInput input = PhOrbbecInput::Camera;
  std::string serial;
  std::string address;
  std::string recordingPath;
  bool recordingRepeat = true;
  bool color = true;
  bool depth = true;
  bool infrared = false;
  bool imu = false;
  // Depth and infrared share the imager, so they share a mode.
  Mode depthMode;
  Mode colorMode;
  bool registerColor = true;
  bool alignDepthToColor = false;

  bool operator==(const Config &) const = default;
};

// The sensors a config declares, created by the resource on its own thread
// and published into by the driver. A stereo camera's two infrared imagers
// are both declared; a single-imager camera only publishes the first.
struct Sensors {
  std::shared_ptr<PhCameraSensor> color;
  std::shared_ptr<PhDepthSensor> depth;
  std::shared_ptr<PhCameraSensor> infrared1;
  std::shared_ptr<PhCameraSensor> infrared2;
  std::shared_ptr<PhImuSensor> imu;
};

// ── The SDK, once per process ──────────────────────────────────────────────
// Orbbec recommends one context per process: it owns the USB and network
// enumeration and their threads. Made when a camera is first wanted, let go
// by stopAll() before the module is unloaded.

std::mutex g_contextMutex;
std::shared_ptr<ob::Context> g_context;

void logFromSdk(OBLogSeverity severity, const char *message) {
  std::string text = message ? message : "";
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    text.pop_back();
  if (severity >= OB_LOG_SEVERITY_ERROR)
    PH_LOG_ERROR("orbbec: {}", text);
  else
    PH_LOG_WARN("orbbec: {}", text);
}

// The SDK logs to the console and to a "Log" folder in the working directory
// by default. Into the engine's log instead -- warnings and worse -- and
// nowhere else. Said again once the context exists: making it reads the
// SDK's configuration file, which may say otherwise.
void routeSdkLog() {
  try {
    ob::Context::setLoggerToConsole(OB_LOG_SEVERITY_OFF);
    ob::Context::setLoggerToFile(OB_LOG_SEVERITY_OFF, "");
    ob::Context::setLoggerToCallback(OB_LOG_SEVERITY_WARN, logFromSdk);
  } catch (const std::exception &e) {
    PH_LOG_WARN("orbbec: could not take over the SDK's log: {}", e.what());
  }
}

std::shared_ptr<ob::Context> context() {
  std::lock_guard<std::mutex> lock(g_contextMutex);
  if (!g_context) {
    routeSdkLog();
    g_context = std::make_shared<ob::Context>();
    routeSdkLog();
    try {
      // Femto Mega, Gemini 335Le ...: listed with the USB ones.
      g_context->enableNetDeviceEnumeration(true);
    } catch (const std::exception &e) {
      PH_LOG_WARN("orbbec: network cameras will not be found: {}", e.what());
    }
  }
  return g_context;
}

void releaseContext() {
  std::lock_guard<std::mutex> lock(g_contextMutex);
  g_context.reset();
  try {
    // The callback is this module's code.
    ob::Context::setLoggerToCallback(OB_LOG_SEVERITY_OFF, nullptr);
  } catch (const std::exception &) {
  }
}

// One camera, one driver: the serials being streamed by this module.
std::mutex g_claimsMutex;
std::set<std::string> g_claims;

PhSensorDistortion toDistortion(OBCameraDistortionModel model) {
  switch (model) {
  case OB_DISTORTION_MODIFIED_BROWN_CONRADY:
  case OB_DISTORTION_BROWN_CONRADY:
  case OB_DISTORTION_BROWN_CONRADY_K6:
    return PhSensorDistortion::BrownConrady;
  case OB_DISTORTION_INVERSE_BROWN_CONRADY:
    return PhSensorDistortion::InverseBrownConrady;
  case OB_DISTORTION_KANNALA_BRANDT4:
    return PhSensorDistortion::KannalaBrandt4;
  default:
    return PhSensorDistortion::None;
  }
}

PhSensorIntrinsics intrinsicsOf(const std::shared_ptr<ob::VideoFrame> &frame) {
  PhSensorIntrinsics k;
  auto profile = frame->getStreamProfile()->as<ob::VideoStreamProfile>();
  const OBCameraIntrinsic in = profile->getIntrinsic();
  const OBCameraDistortion d = profile->getDistortion();
  k.width = static_cast<int>(frame->getWidth());
  k.height = static_cast<int>(frame->getHeight());
  k.fx = in.fx;
  k.fy = in.fy;
  k.cx = in.cx;
  k.cy = in.cy;
  k.distortion = toDistortion(d.model);
  if (k.distortion == PhSensorDistortion::KannalaBrandt4)
    k.coeffs = {d.k1, d.k2, d.k3, d.k4, 0.0f};
  else
    // OpenCV's order. The rational model's k4..k6 have no place here.
    k.coeffs = {d.k1, d.k2, d.p1, d.p2, d.k3};
  return k;
}

// Orbbec stores rotation row-major and translation in millimetres:
// to = R * from + t.
PhMatrix4f toMatrix(const OBExtrinsic &e) {
  PhMatrix4f m = PhMatrix4f::Identity();
  for (int row = 0; row < 3; ++row) {
    for (int col = 0; col < 3; ++col)
      m(row, col) = e.rot[row * 3 + col];
    m(row, 3) = e.trans[row] * 0.001f;
  }
  return m;
}

PhSensorStamp stampOf(const std::shared_ptr<ob::Frame> &frame) {
  PhSensorStamp stamp;
  stamp.sequence = frame->getIndex();
  stamp.deviceTimeNs = static_cast<int64_t>(frame->getTimeStampUs()) * 1000;
  return stamp;
}

// Frame buffers, kept for the next frame: a multi-megabyte allocation is
// fresh pages from the OS every time. A buffer is handed out again once
// nothing but the pool holds it.
class ImagePool {
public:
  std::shared_ptr<PhImage> acquire(int width, int height,
                                   PhPixelFormat format) {
    for (const auto &image : _images)
      if (image.use_count() == 1 && image->width() == width &&
          image->height() == height && image->format() == format)
        return image;
    auto image = std::make_shared<PhImage>(width, height, format);
    if (_images.size() >= kCapacity)
      _images.erase(_images.begin());
    _images.push_back(image);
    return image;
  }

private:
  static constexpr size_t kCapacity = 6;
  std::vector<std::shared_ptr<PhImage>> _images;
};

// An 8-bit picture of a frame that is RGB or single-channel 8-bit, row by
// row (the SDK packs rows tightly).
std::shared_ptr<PhImage> copyImage(const std::shared_ptr<ob::VideoFrame> &frame,
                                   PhPixelFormat format, ImagePool &pool) {
  const int w = static_cast<int>(frame->getWidth());
  const int h = static_cast<int>(frame->getHeight());
  const size_t bytes = phImageRowBytes(w, format) * h;
  if (frame->getDataSize() < bytes)
    return nullptr;
  auto image = pool.acquire(w, h, format);
  std::memcpy(image->data(), frame->getData(), bytes);
  return image;
}

// A 16-bit infrared frame as 8 bits. The imagers report 10 bits; the top
// ones carry the picture.
std::shared_ptr<PhImage>
infraredImage(const std::shared_ptr<ob::VideoFrame> &frame, ImagePool &pool) {
  if (frame->getFormat() == OB_FORMAT_Y8)
    return copyImage(frame, PhPixelFormat::R8, pool);
  const int w = static_cast<int>(frame->getWidth());
  const int h = static_cast<int>(frame->getHeight());
  if (frame->getDataSize() < static_cast<size_t>(w) * h * 2)
    return nullptr;
  const unsigned bits =
      std::clamp<unsigned>(frame->getPixelAvailableBitSize(), 8u, 16u);
  auto image = pool.acquire(w, h, PhPixelFormat::R8);
  const auto *src = reinterpret_cast<const uint16_t *>(frame->getData());
  uint8_t *dst = image->data();
  for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i)
    dst[i] =
        static_cast<uint8_t>(std::min<unsigned>(src[i] >> (bits - 8), 255));
  return image;
}

std::shared_ptr<PhImage>
depthImage(const std::shared_ptr<ob::DepthFrame> &frame, ImagePool &pool) {
  const int w = static_cast<int>(frame->getWidth());
  const int h = static_cast<int>(frame->getHeight());
  if (frame->getDataSize() < static_cast<size_t>(w) * h * 2)
    return nullptr;
  // Each step is valueScale millimetres.
  const float scale = frame->getValueScale() * 0.001f;
  auto image = pool.acquire(w, h, PhPixelFormat::R32F);
  auto *dst = reinterpret_cast<float *>(image->data());
  const auto *src = reinterpret_cast<const uint16_t *>(frame->getData());
  for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i)
    dst[i] = static_cast<float>(src[i]) * scale;
  return image;
}

// The conversion a colour format needs to become RGB; nullopt for RGB itself
// or one the SDK cannot turn.
std::optional<OBConvertFormat> toRgb(OBFormat format) {
  switch (format) {
  case OB_FORMAT_MJPG:
    return FORMAT_MJPG_TO_RGB;
  case OB_FORMAT_YUYV:
    return FORMAT_YUYV_TO_RGB;
  case OB_FORMAT_UYVY:
    return FORMAT_UYVY_TO_RGB;
  case OB_FORMAT_NV12:
    return FORMAT_NV12_TO_RGB;
  case OB_FORMAT_NV21:
    return FORMAT_NV21_TO_RGB;
  case OB_FORMAT_I420:
    return FORMAT_I420_TO_RGB;
  case OB_FORMAT_BGR:
    return FORMAT_BGR_TO_RGB;
  case OB_FORMAT_RGBA:
    return FORMAT_RGBA_TO_RGB;
  default:
    return std::nullopt;
  }
}

// A profile of `sensor` in one of `formats` (in order of preference) at
// `mode`; failing that, at the camera's default. Null when the camera has no
// such sensor or nothing it can turn into one of those.
std::shared_ptr<ob::VideoStreamProfile>
pickProfile(ob::Pipeline &pipeline, OBSensorType sensor, const Mode &mode,
            std::initializer_list<OBFormat> formats, bool &fellBack) {
  std::shared_ptr<ob::StreamProfileList> list;
  try {
    list = pipeline.getStreamProfileList(sensor);
  } catch (const ob::Error &) {
    return nullptr; // the camera has none
  }
  if (!list || list->getCount() == 0)
    return nullptr;
  auto find = [&](const Mode &m) -> std::shared_ptr<ob::VideoStreamProfile> {
    for (OBFormat format : formats) {
      try {
        if (auto profile =
                list->getVideoStreamProfile(m.width, m.height, format, m.fps))
          return profile;
      } catch (const ob::Error &) {
      }
    }
    return nullptr;
  };
  if (auto profile = find(mode))
    return profile;
  if (mode.isDefault())
    return nullptr;
  fellBack = true;
  return find(Mode{});
}

std::vector<Mode> modesOf(ob::Pipeline &pipeline, OBSensorType sensor) {
  std::vector<Mode> modes;
  try {
    auto list = pipeline.getStreamProfileList(sensor);
    for (uint32_t i = 0; list && i < list->getCount(); ++i) {
      auto profile = list->getProfile(i);
      if (!profile->is<ob::VideoStreamProfile>())
        continue;
      auto video = profile->as<ob::VideoStreamProfile>();
      const Mode mode{static_cast<int>(video->getWidth()),
                      static_cast<int>(video->getHeight()),
                      static_cast<int>(video->getFps())};
      if (std::ranges::find(modes, mode) == modes.end())
        modes.push_back(mode);
    }
  } catch (const ob::Error &) {
  }
  std::sort(modes.begin(), modes.end());
  return modes;
}

// A mode dropdown (options_method): the camera's default first, then every
// mode in `modes`. The chosen one stays listed when this camera cannot run it,
// so the panel still shows what is set.
std::string modeListStr(const std::vector<Mode> &modes, const Mode &chosen) {
  std::string list = "\tCamera default";
  for (const Mode &mode : modes)
    list += "\n" + mode.toString() + "\t" + mode.label();
  if (!chosen.isDefault() && std::ranges::find(modes, chosen) == modes.end())
    list +=
        "\n" + chosen.toString() + "\t" + chosen.label() + " (not available)";
  return list;
}

// Connected cameras, as the property panel asks for them. Listing does not
// open anything, but it is asked on every refresh, so kept for a moment.
struct Camera {
  std::string serial;
  std::string name;
};

std::vector<Camera> connectedCameras() {
  constexpr auto kFresh = std::chrono::seconds(2);
  static std::mutex mutex;
  static std::vector<Camera> cached;
  static Clock::time_point taken;
  std::lock_guard<std::mutex> lock(mutex);
  if (taken != Clock::time_point{} && Clock::now() - taken < kFresh)
    return cached;
  std::vector<Camera> cameras;
  try {
    auto list = context()->queryDeviceList();
    for (uint32_t i = 0; list && i < list->getCount(); ++i) {
      Camera camera;
      camera.serial = list->getSerialNumber(i);
      camera.name = list->getName(i);
      if (!camera.serial.empty())
        cameras.push_back(std::move(camera));
    }
  } catch (const std::exception &e) {
    PH_LOG_WARN("orbbec: could not enumerate cameras: {}", e.what());
  }
  cached = cameras;
  taken = Clock::now();
  return cameras;
}

// What a running camera offers, kept for the mode dropdowns: the SDK can only
// say once a camera is open, and the panel must not open one.
struct Offered {
  std::vector<Mode> depthModes;
  std::vector<Mode> colorModes;
};

// A running camera: its pipeline, its claim, and the turn from what it hands
// over to what the sensors publish. Made and destroyed on the driver thread.
class Session {
public:
  // Null when it cannot start; `why` then says so, for the caller to log once
  // rather than once per retry.
  static std::unique_ptr<Session> start(const Config &config,
                                        const Sensors &sensors,
                                        std::string &deviceName,
                                        Offered &offered, std::string &why) {
    auto session = std::unique_ptr<Session>(new Session(sensors));
    try {
      if (!session->open(config, deviceName, offered, why))
        return nullptr;
    } catch (const std::exception &e) {
      why = (session->_serial.empty() ? std::string("the camera")
                                      : session->_serial) +
            " failed to start: " + e.what();
      return nullptr;
    }
    return session;
  }

  ~Session() {
    for (auto &sensor : _imuSensors) {
      try {
        sensor->stop();
      } catch (const std::exception &) {
      }
    }
    if (_pipeline) {
      try {
        _pipeline->stop();
      } catch (const std::exception &e) {
        PH_LOG_WARN("orbbec: {} failed to stop: {}", _serial, e.what());
      }
    }
    if (_claimed) {
      std::lock_guard<std::mutex> lock(g_claimsMutex);
      g_claims.erase(_serial);
    }
  }

  const std::string &serial() const { return _serial; }

  // A recording played to its end.
  bool ended() const { return _ended.load(); }

  // One frame set, published. False when none arrived in time.
  bool pump() {
    if (!_hasVideo) {
      // Motion only: the IMU publishes from its own callback.
      std::this_thread::sleep_for(std::chrono::milliseconds(kPollTimeoutMs));
      std::lock_guard<std::mutex> lock(_motionMutex);
      const bool arrived = _motionCount != _motionSeen;
      _motionSeen = _motionCount;
      return arrived;
    }
    auto set = _pipeline->waitForFrameset(kPollTimeoutMs);
    if (!set)
      return false;
    publish(set);
    return true;
  }

private:
  explicit Session(const Sensors &sensors) : _sensors(sensors) {}

  bool open(const Config &config, std::string &deviceName, Offered &offered,
            std::string &why) {
    std::shared_ptr<ob::Device> device;
    if (config.input == PhOrbbecInput::Recording) {
      if (config.recordingPath.empty()) {
        why = "no recording chosen";
        return false;
      }
      const std::filesystem::path file =
          PhFilePath::resolve(config.recordingPath);
      std::error_code error;
      if (!std::filesystem::is_regular_file(file, error)) {
        why = config.recordingPath + " does not exist";
        return false;
      }
      auto playback =
          std::make_shared<ob::PlaybackDevice>(PhFilePath::toUtf8(file));
      std::weak_ptr<std::atomic<bool>> ended = _endedFlag;
      playback->setPlaybackStatusChangeCallback([ended](OBPlaybackStatus s) {
        if (s == OB_PLAYBACK_STOPPED)
          if (auto flag = ended.lock())
            flag->store(true);
      });
      device = playback;
      _serial = config.recordingPath;
    } else {
      auto ctx = context();
      if (!config.address.empty()) {
        device = ctx->createNetDevice(config.address.c_str(), kNetworkPort);
      } else {
        auto list = ctx->queryDeviceList();
        for (uint32_t i = 0; list && i < list->getCount(); ++i) {
          const std::string serial = list->getSerialNumber(i);
          if (!config.serial.empty() ? serial == config.serial
                                     : !isClaimed(serial)) {
            device = list->getDevice(i);
            break;
          }
        }
      }
      if (!device) {
        why = config.serial.empty() ? "no camera connected"
                                    : config.serial + " is not connected";
        return false;
      }
      _serial = device->getDeviceInfo()->getSerialNumber();
      std::lock_guard<std::mutex> lock(g_claimsMutex);
      if (!g_claims.insert(_serial).second) {
        why = _serial + " is already driven by another asset";
        return false;
      }
      _claimed = true;
    }
    deviceName = device->getDeviceInfo()->getName();

    _pipeline = std::make_shared<ob::Pipeline>(device);
    offered.depthModes = modesOf(*_pipeline, OB_SENSOR_DEPTH);
    offered.colorModes = modesOf(*_pipeline, OB_SENSOR_COLOR);

    // Only what the camera has: a camera asked for an IMU it lacks still
    // gives depth.
    auto streams = std::make_shared<ob::Config>();
    bool fellBack = false;
    if (_sensors.color) {
      _colorProfile = pickProfile(
          *_pipeline, OB_SENSOR_COLOR, config.colorMode,
          {OB_FORMAT_RGB, OB_FORMAT_MJPG, OB_FORMAT_YUYV, OB_FORMAT_UYVY,
           OB_FORMAT_NV12, OB_FORMAT_BGR, OB_FORMAT_ANY},
          fellBack);
      if (_colorProfile) {
        if (auto convert = toRgb(_colorProfile->getFormat())) {
          _toRgb = std::make_shared<ob::FormatConvertFilter>();
          _toRgb->setFormatConvertType(*convert);
        } else if (_colorProfile->getFormat() != OB_FORMAT_RGB) {
          _colorProfile = nullptr; // nothing to turn it into RGB with
        }
      }
      if (_colorProfile)
        streams->enableStream(_colorProfile);
    }
    if (_sensors.depth) {
      _depthProfile =
          pickProfile(*_pipeline, OB_SENSOR_DEPTH, config.depthMode,
                      {OB_FORMAT_Y16, OB_FORMAT_Z16, OB_FORMAT_ANY}, fellBack);
      if (_depthProfile)
        streams->enableStream(_depthProfile);
    }
    if (_sensors.infrared1) {
      // A stereo camera's two imagers, or a ToF camera's one.
      for (auto [sensor, profile] :
           {std::pair{OB_SENSOR_IR_LEFT, &_infraredProfiles[0]},
            std::pair{OB_SENSOR_IR_RIGHT, &_infraredProfiles[1]}})
        *profile = pickProfile(*_pipeline, sensor, config.depthMode,
                               {OB_FORMAT_Y8, OB_FORMAT_Y16}, fellBack);
      if (!_infraredProfiles[0])
        _infraredProfiles[0] =
            pickProfile(*_pipeline, OB_SENSOR_IR, config.depthMode,
                        {OB_FORMAT_Y8, OB_FORMAT_Y16}, fellBack);
      for (const auto &profile : _infraredProfiles)
        if (profile)
          streams->enableStream(profile);
    }
    if (fellBack)
      PH_LOG_WARN("orbbec: {} cannot run the requested mode -- using its "
                  "defaults",
                  _serial);
    _hasVideo = _colorProfile || _depthProfile || _infraredProfiles[0] ||
                _infraredProfiles[1];
    if (!_hasVideo && !_sensors.imu) {
      why = _serial + " has none of the streams asked for";
      return false;
    }

    if (_hasVideo) {
      // A frame set as soon as any stream has a frame, rather than waiting
      // for all of them: a ToF camera's depth and colour need not tick
      // together.
      streams->setFrameAggregateOutputMode(
          OB_FRAME_AGGREGATE_OUTPUT_ANY_SITUATION);
      _pipeline->start(streams);
    }

    const bool colorAndDepth = _colorProfile && _depthProfile;
    // Registration resamples pixels, which needs them as RGB in the frame set.
    const bool canAlign =
        colorAndDepth && _colorProfile->getFormat() == OB_FORMAT_RGB;
    if (colorAndDepth && !canAlign &&
        (config.registerColor || config.alignDepthToColor))
      PH_LOG_WARN("orbbec: {} sends colour as {}, which cannot be registered "
                  "to depth",
                  _serial, static_cast<int>(_colorProfile->getFormat()));
    _alignToColor = canAlign && config.alignDepthToColor;
    _registerColor = canAlign && !_alignToColor && config.registerColor;
    if (_alignToColor)
      _align = std::make_shared<ob::Align>(OB_STREAM_COLOR);
    else if (_registerColor)
      _align = std::make_shared<ob::Align>(OB_STREAM_DEPTH);

    if (_sensors.imu)
      startImu(*device);
    placeSensors(config);
    return true;
  }

  static bool isClaimed(const std::string &serial) {
    std::lock_guard<std::mutex> lock(g_claimsMutex);
    return g_claims.contains(serial);
  }

  void startImu(ob::Device &device) {
    for (OBSensorType type : {OB_SENSOR_ACCEL, OB_SENSOR_GYRO}) {
      std::shared_ptr<ob::Sensor> sensor;
      try {
        sensor = device.getSensor(type);
      } catch (const ob::Error &) {
        continue; // no IMU on this camera
      }
      auto list = sensor->getStreamProfileList();
      if (!list || list->getCount() == 0)
        continue;
      auto profile = list->getProfile(0);
      (type == OB_SENSOR_ACCEL ? _accelProfile : _gyroProfile) = profile;
      sensor->start(profile, [this](std::shared_ptr<ob::Frame> frame) {
        onMotion(frame);
      });
      _imuSensors.push_back(sensor);
    }
  }

  // Each sensor's pose in the depth camera's frame, from the camera's own
  // calibration. Without depth, the first video stream is the reference.
  void placeSensors(const Config &config) {
    std::shared_ptr<ob::StreamProfile> reference = _depthProfile;
    if (!reference)
      reference =
          _colorProfile
              ? std::static_pointer_cast<ob::StreamProfile>(_colorProfile)
              : _infraredProfiles[0];
    if (!reference)
      reference = _accelProfile;
    if (!reference)
      return;
    auto poseOf = [&](const std::shared_ptr<ob::StreamProfile> &profile)
        -> std::optional<PhMatrix4f> {
      if (!profile)
        return std::nullopt;
      try {
        return toMatrix(profile->getExtrinsicTo(reference));
      } catch (const ob::Error &) {
        return PhMatrix4f::Identity(); // not calibrated against depth
      }
    };
    if (auto pose = poseOf(_colorProfile); pose && _sensors.color)
      _sensors.color->setToDevice(*pose);
    if (auto pose = poseOf(_infraredProfiles[0]); pose && _sensors.infrared1)
      _sensors.infrared1->setToDevice(*pose);
    if (auto pose = poseOf(_infraredProfiles[1]); pose && _sensors.infrared2)
      _sensors.infrared2->setToDevice(*pose);
    if (auto pose = poseOf(_gyroProfile ? _gyroProfile : _accelProfile);
        pose && _sensors.imu)
      _sensors.imu->setToDevice(*pose);
    if (_sensors.depth) {
      // Depth aligned to colour sits on the colour grid, so in its frame.
      auto colorPose = poseOf(_colorProfile);
      _sensors.depth->setToDevice(config.alignDepthToColor && _alignToColor &&
                                          colorPose
                                      ? *colorPose
                                      : PhMatrix4f::Identity());
    }
  }

  std::shared_ptr<ob::VideoFrame>
  rgbColor(const std::shared_ptr<ob::Frame> &frame) {
    if (!frame)
      return nullptr;
    std::shared_ptr<ob::Frame> rgb = frame;
    if (frame->getFormat() != OB_FORMAT_RGB) {
      if (!_toRgb)
        return nullptr;
      rgb = _toRgb->process(frame);
      if (!rgb || rgb->getFormat() != OB_FORMAT_RGB)
        return nullptr;
    }
    return rgb->as<ob::VideoFrame>();
  }

  void publish(const std::shared_ptr<ob::FrameSet> &set) {
    std::shared_ptr<const PhImage> colorImage;
    if (auto color = rgbColor(set->getColorFrame())) {
      colorImage = copyImage(color, PhPixelFormat::RGB8, _colorPool);
      if (_sensors.color && colorImage) {
        PhCameraFrame frame;
        frame.stamp = stampOf(color);
        frame.image = colorImage;
        frame.intrinsics = intrinsicsOf(color);
        _sensors.color->publish(std::move(frame));
      }
    }

    auto publishInfrared = [&](std::shared_ptr<ob::Frame> raw,
                               const std::shared_ptr<PhCameraSensor> &sensor,
                               ImagePool &pool) {
      if (!sensor || !raw)
        return;
      auto infrared = raw->as<ob::VideoFrame>();
      auto image = infraredImage(infrared, pool);
      if (!image)
        return;
      PhCameraFrame frame;
      frame.stamp = stampOf(infrared);
      frame.image = std::move(image);
      frame.intrinsics = intrinsicsOf(infrared);
      sensor->publish(std::move(frame));
    };
    if (_infraredProfiles[1]) {
      publishInfrared(set->getFrame(OB_FRAME_IR_LEFT), _sensors.infrared1,
                      _infraredPools[0]);
      publishInfrared(set->getFrame(OB_FRAME_IR_RIGHT), _sensors.infrared2,
                      _infraredPools[1]);
    } else if (_infraredProfiles[0]) {
      auto frame = set->getFrame(OB_FRAME_IR_LEFT);
      publishInfrared(frame ? frame : set->getIrFrame(), _sensors.infrared1,
                      _infraredPools[0]);
    }

    if (!_sensors.depth || !set->getDepthFrame())
      return;
    std::shared_ptr<ob::FrameSet> aligned = set;
    if (_align && set->getColorFrame()) {
      if (auto result = _align->process(set))
        aligned = result->as<ob::FrameSet>();
    }
    auto depth = aligned->getDepthFrame();
    if (!depth)
      return;
    auto metres = depthImage(depth, _depthPool);
    if (!metres)
      return;
    PhDepthFrame frame;
    frame.stamp = stampOf(depth);
    frame.depth = std::move(metres);
    frame.intrinsics = intrinsicsOf(depth);
    if (_alignToColor)
      frame.color = colorImage; // depth is on the colour grid now
    else if (_registerColor)
      if (auto color = rgbColor(aligned->getColorFrame()))
        frame.color = copyImage(color, PhPixelFormat::RGB8, _registeredPool);
    _sensors.depth->publish(std::move(frame));
  }

  // On the SDK's thread. Accelerometer and gyroscope arrive separately; each
  // sample carries the other's last value alongside.
  void onMotion(const std::shared_ptr<ob::Frame> &motion) {
    if (!_sensors.imu || !motion)
      return;
    PhImuFrame frame;
    {
      std::lock_guard<std::mutex> lock(_motionMutex);
      // m/s^2 and rad/s, as the SDK reads the camera IMUs.
      if (motion->getType() == OB_FRAME_ACCEL) {
        const OBAccelValue v = motion->as<ob::AccelFrame>()->getValue();
        _accel = PhVector3f(v.x, v.y, v.z);
        frame.hasAccel = true;
      } else if (motion->getType() == OB_FRAME_GYRO) {
        const OBGyroValue v = motion->as<ob::GyroFrame>()->getValue();
        _gyro = PhVector3f(v.x, v.y, v.z);
        frame.hasGyro = true;
      } else {
        return;
      }
      frame.accel = _accel;
      frame.gyro = _gyro;
      ++_motionCount;
    }
    frame.stamp = stampOf(motion);
    _sensors.imu->publish(std::move(frame));
  }

  Sensors _sensors;
  std::string _serial;
  bool _claimed = false;
  std::shared_ptr<ob::Pipeline> _pipeline;
  std::shared_ptr<ob::VideoStreamProfile> _colorProfile;
  std::shared_ptr<ob::VideoStreamProfile> _depthProfile;
  std::shared_ptr<ob::VideoStreamProfile> _infraredProfiles[2];
  std::shared_ptr<ob::StreamProfile> _accelProfile;
  std::shared_ptr<ob::StreamProfile> _gyroProfile;
  std::vector<std::shared_ptr<ob::Sensor>> _imuSensors;
  std::shared_ptr<ob::FormatConvertFilter> _toRgb;
  std::shared_ptr<ob::Align> _align;
  bool _alignToColor = false;
  bool _registerColor = false;
  bool _hasVideo = false;

  // Set from the SDK's playback thread, which may outlive the session's
  // callbacks by a moment: owned jointly.
  std::shared_ptr<std::atomic<bool>> _endedFlag =
      std::make_shared<std::atomic<bool>>(false);
  std::atomic<bool> &_ended = *_endedFlag;

  ImagePool _colorPool;
  ImagePool _infraredPools[2];
  ImagePool _depthPool;
  ImagePool _registeredPool;

  std::mutex _motionMutex;
  PhVector3f _accel = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f _gyro = PhVector3f(0.0f, 0.0f, 0.0f);
  uint64_t _motionCount = 0;
  uint64_t _motionSeen = 0;
};

} // namespace

struct PhOrbbecDeviceResource::Impl {
  PhOrbbecDeviceResource *owner = nullptr;

  mutable std::mutex mutex;
  Config config;
  uint64_t configRevision = 0;
  Sensors sensors;
  std::string deviceName;
  Offered offered;

  std::condition_variable_any wake;
  std::jthread driver;

  Config snapshot() const {
    std::lock_guard<std::mutex> lock(mutex);
    return config;
  }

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

  // The driver thread: (re)start the camera when its config changes or it
  // goes away, and pump frames in between.
  void run(std::stop_token stop) {
    std::unique_ptr<Session> session;
    uint64_t runningRevision = 0;
    bool failing = false;
    std::string failure;
    auto nextAttempt = Clock::time_point{};
    auto lastFrame = Clock::now();

    auto wait = [&](std::chrono::milliseconds duration) {
      std::unique_lock<std::mutex> lock(mutex);
      wake.wait_for(lock, stop, duration, [] { return false; });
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
        owner->setStreaming(false);
        nextAttempt = {};
      }

      if (session && session->ended()) {
        session.reset();
        owner->setStreaming(false);
        if (!config.recordingRepeat) {
          PH_LOG_INFO("orbbec: {} played to the end", config.recordingPath);
          // Idle until the settings change.
          runningRevision = revision;
          while (!stop.stop_requested()) {
            {
              std::lock_guard<std::mutex> lock(mutex);
              if (configRevision != runningRevision)
                break;
            }
            wait(std::chrono::milliseconds(kPollTimeoutMs));
          }
          continue;
        }
      }

      if (!session) {
        if (Clock::now() < nextAttempt) {
          wait(std::chrono::milliseconds(kPollTimeoutMs));
          continue;
        }
        std::string name, why;
        Offered offered;
        session = Session::start(config, current, name, offered, why);
        runningRevision = revision;
        if (!session) {
          // Once per reason: a camera that stays unplugged says so once, and
          // a different failure after it is news again.
          if (!failing || why != failure)
            PH_LOG_WARN("orbbec: {} -- retrying every second", why);
          failing = true;
          failure = why;
          nextAttempt = Clock::now() + kRetryInterval;
          continue;
        }
        PH_LOG_INFO("orbbec: streaming {} ({})", name, session->serial());
        {
          std::lock_guard<std::mutex> lock(mutex);
          deviceName = name;
          this->offered = std::move(offered);
        }
        failing = false;
        lastFrame = Clock::now();
        owner->setStreaming(true);
      }

      bool got = false;
      try {
        got = session->pump();
      } catch (const std::exception &e) {
        PH_LOG_WARN("orbbec: {} dropped a frame: {}", session->serial(),
                    e.what());
      }
      if (got) {
        lastFrame = Clock::now();
      } else if (Clock::now() - lastFrame > kStallTimeout &&
                 !session->ended()) {
        PH_LOG_WARN("orbbec: {} stopped sending frames -- restarting",
                    session->serial());
        session.reset();
        owner->setStreaming(false);
      }
    }
    session.reset();
    owner->setStreaming(false);
  }
};

namespace {

// Every resource whose driver may be running, for stopAll().
std::mutex g_liveMutex;
std::vector<std::weak_ptr<PhOrbbecDeviceResource::Impl>> g_live;

} // namespace

PhOrbbecDeviceResource::PhOrbbecDeviceResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  declareSensors();
  std::lock_guard<std::mutex> lock(g_liveMutex);
  std::erase_if(g_live, [](const auto &weak) { return weak.expired(); });
  g_live.push_back(_impl);
}

PhOrbbecDeviceResource::~PhOrbbecDeviceResource() { _impl->stopDriver(); }

void PhOrbbecDeviceResource::stopAll() {
  std::vector<std::shared_ptr<Impl>> live;
  {
    std::lock_guard<std::mutex> lock(g_liveMutex);
    for (const auto &weak : g_live)
      if (auto impl = weak.lock())
        live.push_back(std::move(impl));
  }
  for (auto &impl : live)
    impl->stopDriver();
  releaseContext();
}

void PhOrbbecDeviceResource::onEnable() { _impl->startDriver(); }

void PhOrbbecDeviceResource::onDisable() { _impl->stopDriver(); }

void PhOrbbecDeviceResource::declareSensors() {
  Sensors sensors;
  std::vector<std::shared_ptr<PhSensor>> declared;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    const Config &config = _impl->config;
    // Kept across a redeclaration when still wanted, so a consumer holding one
    // keeps receiving from it.
    const Sensors &old = _impl->sensors;
    if (config.color)
      sensors.color =
          old.color ? old.color : std::make_shared<PhCameraSensor>("Color");
    if (config.depth)
      sensors.depth =
          old.depth ? old.depth : std::make_shared<PhDepthSensor>("Depth");
    if (config.infrared) {
      sensors.infrared1 = old.infrared1
                              ? old.infrared1
                              : std::make_shared<PhCameraSensor>("Infrared 1");
      sensors.infrared2 = old.infrared2
                              ? old.infrared2
                              : std::make_shared<PhCameraSensor>("Infrared 2");
    }
    if (config.imu)
      sensors.imu =
          old.imu ? old.imu : std::make_shared<PhImuSensor>("IMU", kImuHistory);
    _impl->sensors = sensors;
    ++_impl->configRevision;
  }
  _impl->wake.notify_all();
  for (const std::shared_ptr<PhSensor> &sensor :
       {std::static_pointer_cast<PhSensor>(sensors.color),
        std::static_pointer_cast<PhSensor>(sensors.depth),
        std::static_pointer_cast<PhSensor>(sensors.infrared1),
        std::static_pointer_cast<PhSensor>(sensors.infrared2),
        std::static_pointer_cast<PhSensor>(sensors.imu)})
    if (sensor)
      declared.push_back(sensor);
  setSensors(std::move(declared));
}

// A setting that changes what streams: restart (the assignment did), and
// redeclare the sensors when it adds or removes one.
void PhOrbbecDeviceResource::configured(const char *property, bool redeclare) {
  if (redeclare)
    declareSensors();
  notifyPropertyChanged(property);
}

PhOrbbecInput PhOrbbecDeviceResource::getInput() const {
  return _impl->get(&Config::input);
}
void PhOrbbecDeviceResource::setInput(PhOrbbecInput input) {
  if (_impl->assign(&Config::input, input))
    configured("input", false);
}

const std::string &PhOrbbecDeviceResource::getSerial() const {
  return _impl->config.serial;
}
void PhOrbbecDeviceResource::setSerial(const std::string &serial) {
  if (_impl->assign(&Config::serial, serial))
    configured("serial", false);
}

std::string PhOrbbecDeviceResource::getDeviceListStr() const {
  std::string list;
  for (const Camera &camera : connectedCameras()) {
    if (!list.empty())
      list += '\n';
    list += camera.serial + "\t" + camera.name + " (" + camera.serial + ")";
  }
  return list;
}

const std::string &PhOrbbecDeviceResource::getAddress() const {
  return _impl->config.address;
}
void PhOrbbecDeviceResource::setAddress(const std::string &address) {
  if (_impl->assign(&Config::address, address))
    configured("address", false);
}

std::string PhOrbbecDeviceResource::getDeviceName() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->deviceName;
}

const std::string &PhOrbbecDeviceResource::getRecordingPath() const {
  return _impl->config.recordingPath;
}
void PhOrbbecDeviceResource::setRecordingPath(const std::string &path) {
  if (_impl->assign(&Config::recordingPath, path))
    configured("recordingPath", false);
}

bool PhOrbbecDeviceResource::getRecordingRepeat() const {
  return _impl->get(&Config::recordingRepeat);
}
void PhOrbbecDeviceResource::setRecordingRepeat(bool repeat) {
  if (_impl->assign(&Config::recordingRepeat, repeat))
    configured("recordingRepeat", false);
}

bool PhOrbbecDeviceResource::getColor() const {
  return _impl->get(&Config::color);
}
void PhOrbbecDeviceResource::setColor(bool enabled) {
  if (_impl->assign(&Config::color, enabled))
    configured("color", true);
}

bool PhOrbbecDeviceResource::getDepth() const {
  return _impl->get(&Config::depth);
}
void PhOrbbecDeviceResource::setDepth(bool enabled) {
  if (_impl->assign(&Config::depth, enabled))
    configured("depth", true);
}

bool PhOrbbecDeviceResource::getInfrared() const {
  return _impl->get(&Config::infrared);
}
void PhOrbbecDeviceResource::setInfrared(bool enabled) {
  if (_impl->assign(&Config::infrared, enabled))
    configured("infrared", true);
}

bool PhOrbbecDeviceResource::getImu() const { return _impl->get(&Config::imu); }
void PhOrbbecDeviceResource::setImu(bool enabled) {
  if (_impl->assign(&Config::imu, enabled))
    configured("imu", true);
}

std::string PhOrbbecDeviceResource::getDepthMode() const {
  return _impl->get(&Config::depthMode).toString();
}
void PhOrbbecDeviceResource::setDepthMode(const std::string &mode) {
  if (_impl->assign(&Config::depthMode, Mode::parse(mode)))
    configured("depthMode", false);
}

std::string PhOrbbecDeviceResource::getColorMode() const {
  return _impl->get(&Config::colorMode).toString();
}
void PhOrbbecDeviceResource::setColorMode(const std::string &mode) {
  if (_impl->assign(&Config::colorMode, Mode::parse(mode)))
    configured("colorMode", false);
}

std::string PhOrbbecDeviceResource::getDepthModeListStr() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return modeListStr(_impl->offered.depthModes, _impl->config.depthMode);
}

std::string PhOrbbecDeviceResource::getColorModeListStr() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return modeListStr(_impl->offered.colorModes, _impl->config.colorMode);
}

bool PhOrbbecDeviceResource::getRegisterColor() const {
  return _impl->get(&Config::registerColor);
}
void PhOrbbecDeviceResource::setRegisterColor(bool enabled) {
  if (_impl->assign(&Config::registerColor, enabled))
    configured("registerColor", false);
}

bool PhOrbbecDeviceResource::getAlignDepthToColor() const {
  return _impl->get(&Config::alignDepthToColor);
}
void PhOrbbecDeviceResource::setAlignDepthToColor(bool enabled) {
  if (_impl->assign(&Config::alignDepthToColor, enabled))
    configured("alignDepthToColor", false);
}

PH_REGISTRATION {
  // Stored in assets by name, so new inputs are appended, never inserted.
  PhEnum<PhOrbbecInput>("OrbbecInput")
      .module("Orbbec")
      .value("Camera", PhOrbbecInput::Camera)
      .value("Recording", PhOrbbecInput::Recording);

  constexpr int kCamera = static_cast<int>(PhOrbbecInput::Camera);
  constexpr int kRecording = static_cast<int>(PhOrbbecInput::Recording);

  PhType<PhOrbbecDeviceResource>("OrbbecDeviceResource")
      .module("Orbbec")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      // A picture to preview live, and so a source for a Media Player.
      .type_meta(PhMeta::AssetPreview, "media")
      .property("input", &PhOrbbecDeviceResource::getInput,
                &PhOrbbecDeviceResource::setInput)
      .meta(PhMeta::Description,
            "A camera on USB or the network, or a .bag recorded from one.")
      .method("getDeviceListStr", &PhOrbbecDeviceResource::getDeviceListStr)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "serial",
          [](const PhOrbbecDeviceResource &r) { return r.getSerial(); },
          [](PhOrbbecDeviceResource &r, const std::string &v) {
            r.setSerial(v);
          })
      .meta("options_method", "getDeviceListStr")
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCamera)
      .meta(PhMeta::Description,
            "The camera's serial number. Empty takes the first one connected.")
      .property(
          "address",
          [](const PhOrbbecDeviceResource &r) { return r.getAddress(); },
          [](PhOrbbecDeviceResource &r, const std::string &v) {
            r.setAddress(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCamera)
      .meta(PhMeta::Description,
            "A network camera's IP address, for one not found on its own. "
            "Wins over the serial number.")
      .readonly_property("deviceName", &PhOrbbecDeviceResource::getDeviceName)
      .meta(PhMeta::Transient, true)
      .property(
          "recordingPath",
          [](const PhOrbbecDeviceResource &r) { return r.getRecordingPath(); },
          [](PhOrbbecDeviceResource &r, const std::string &v) {
            r.setRecordingPath(v);
          })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Orbbec recording (*.bag)")
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kRecording)
      .meta(PhMeta::Description,
            "A recording made with Orbbec Viewer or the SDK's recorder.")
      .property("recordingRepeat", &PhOrbbecDeviceResource::getRecordingRepeat,
                &PhOrbbecDeviceResource::setRecordingRepeat)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kRecording)
      .meta(PhMeta::Description, "Play the recording again when it ends.")
      .property("color", &PhOrbbecDeviceResource::getColor,
                &PhOrbbecDeviceResource::setColor)
      .property("depth", &PhOrbbecDeviceResource::getDepth,
                &PhOrbbecDeviceResource::setDepth)
      .property("infrared", &PhOrbbecDeviceResource::getInfrared,
                &PhOrbbecDeviceResource::setInfrared)
      .property("imu", &PhOrbbecDeviceResource::getImu,
                &PhOrbbecDeviceResource::setImu)
      .method("getDepthModeListStr",
              &PhOrbbecDeviceResource::getDepthModeListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("depthMode", &PhOrbbecDeviceResource::getDepthMode,
                &PhOrbbecDeviceResource::setDepthMode)
      .meta("options_method", "getDepthModeListStr")
      .meta(PhMeta::Description,
            "Depth (and infrared) resolution and frame rate. The camera's "
            "modes are listed once it has streamed.")
      .method("getColorModeListStr",
              &PhOrbbecDeviceResource::getColorModeListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("colorMode", &PhOrbbecDeviceResource::getColorMode,
                &PhOrbbecDeviceResource::setColorMode)
      .meta("options_method", "getColorModeListStr")
      .meta(PhMeta::Description,
            "Colour resolution and frame rate. The camera's modes are listed "
            "once it has streamed.")
      .property("registerColor", &PhOrbbecDeviceResource::getRegisterColor,
                &PhOrbbecDeviceResource::setRegisterColor)
      .meta(PhMeta::Description,
            "Hand the colour image over on the depth grid, to colour points.")
      .property("alignDepthToColor",
                &PhOrbbecDeviceResource::getAlignDepthToColor,
                &PhOrbbecDeviceResource::setAlignDepthToColor)
      .meta(PhMeta::Description,
            "Resample depth onto the colour grid instead, for overlays in "
            "2D.");
}
