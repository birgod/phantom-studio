#include "PhOrbbecDeviceResource.hpp"
#include "PhDepthCamera.hpp"
#include <PhFilePath.hpp>
#include <PhImage.hpp>
#include <PhLog.hpp>
#include <PhReflection.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>

#include <libobsensor/ObSensor.hpp>

namespace {

using Config = PhDepthCameraConfig;
using ImagePool = PhDepthCameraImagePool;
using Mode = PhDepthCameraMode;
using Sensors = PhDepthCameraSensors;

// A network camera's control port, as Orbbec ships them.
constexpr uint16_t kNetworkPort = 8090;

// Where the frames come from, beside what every depth camera is started with.
struct Source {
  PhOrbbecInput input = PhOrbbecInput::Camera;
  std::string address;
  std::string recordingPath;
  bool recordingRepeat = true;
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

// A running camera: its pipeline, its claim, and the turn from what it hands
// over to what the sensors publish. Made and destroyed on the driver thread.
class Session : public PhDepthCamera {
public:
  // Null when it cannot start; `why` then says so, for the caller to log once
  // rather than once per retry.
  static std::unique_ptr<Session> start(const Config &config,
                                        const Source &source,
                                        const Sensors &sensors,
                                        std::string &why) {
    auto session = std::unique_ptr<Session>(new Session(sensors));
    try {
      if (!session->open(config, source, why))
        return nullptr;
    } catch (const std::exception &e) {
      why = (session->_serial.empty() ? std::string("the camera")
                                      : session->_serial) +
            " failed to start: " + e.what();
      return nullptr;
    }
    return session;
  }

  ~Session() override {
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
    if (_claimed)
      phDepthCameraRelease(_serial);
  }

  const std::string &serial() const override { return _serial; }
  const std::string &name() const override { return _name; }

  // A recording played to its end.
  bool ended() const override { return _ended.load(); }

  PhDepthCameraInfo modes() const override { return _modes; }

  // One frame set, published. False when none arrived in time.
  bool pump(std::chrono::milliseconds timeout) override {
    if (!_hasVideo) {
      // Motion only: the IMU publishes from its own callback.
      std::this_thread::sleep_for(timeout);
      std::lock_guard<std::mutex> lock(_motionMutex);
      const bool arrived = _motionCount != _motionSeen;
      _motionSeen = _motionCount;
      return arrived;
    }
    auto set =
        _pipeline->waitForFrameset(static_cast<uint32_t>(timeout.count()));
    if (!set)
      return false;
    publish(set);
    return true;
  }

private:
  explicit Session(const Sensors &sensors) : _sensors(sensors) {}

  bool open(const Config &config, const Source &source, std::string &why) {
    std::shared_ptr<ob::Device> device;
    if (source.input == PhOrbbecInput::Recording) {
      if (source.recordingPath.empty()) {
        why = "no recording chosen";
        return false;
      }
      const std::filesystem::path file =
          PhFilePath::resolve(source.recordingPath);
      std::error_code error;
      if (!std::filesystem::is_regular_file(file, error)) {
        why = source.recordingPath + " does not exist";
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
      _serial = source.recordingPath;
    } else {
      auto ctx = context();
      if (!source.address.empty()) {
        device = ctx->createNetDevice(source.address.c_str(), kNetworkPort);
      } else {
        auto list = ctx->queryDeviceList();
        for (uint32_t i = 0; list && i < list->getCount(); ++i) {
          const std::string serial = list->getSerialNumber(i);
          if (!config.serial.empty() ? serial == config.serial
                                     : !phDepthCameraIsClaimed(serial)) {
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
      if (!phDepthCameraClaim(_serial)) {
        why = _serial + " is already driven by another asset";
        return false;
      }
      _claimed = true;
    }
    _name = device->getDeviceInfo()->getName();

    _pipeline = std::make_shared<ob::Pipeline>(device);
    _modes.depthModes = modesOf(*_pipeline, OB_SENSOR_DEPTH);
    _modes.colorModes = modesOf(*_pipeline, OB_SENSOR_COLOR);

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
  std::string _name;
  PhDepthCameraInfo _modes;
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
  mutable std::mutex mutex;
  Source source;
};

PhOrbbecDeviceResource::PhOrbbecDeviceResource()
    : _impl(std::make_unique<Impl>()) {}

PhOrbbecDeviceResource::~PhOrbbecDeviceResource() { stopCamera(); }

void PhOrbbecDeviceResource::stopAll() {
  PhDepthCameraResource::stopAll([](PhDepthCameraResource &camera) {
    return dynamic_cast<PhOrbbecDeviceResource *>(&camera) != nullptr;
  });
  releaseContext();
}

std::vector<PhDepthCameraInfo> PhOrbbecDeviceResource::listCameras() const {
  std::vector<PhDepthCameraInfo> cameras;
  auto list = context()->queryDeviceList();
  for (uint32_t i = 0; list && i < list->getCount(); ++i) {
    PhDepthCameraInfo camera;
    camera.serial = list->getSerialNumber(i);
    camera.name = list->getName(i);
    if (!camera.serial.empty())
      cameras.push_back(std::move(camera));
  }
  return cameras;
}

std::unique_ptr<PhDepthCamera>
PhOrbbecDeviceResource::openCamera(const PhDepthCameraConfig &config,
                                   const PhDepthCameraSensors &sensors,
                                   std::string &why) {
  Source source;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    source = _impl->source;
  }
  return Session::start(config, source, sensors, why);
}

bool PhOrbbecDeviceResource::repeatsWhenEnded() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->source.recordingRepeat;
}

PhOrbbecInput PhOrbbecDeviceResource::getInput() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->source.input;
}
void PhOrbbecDeviceResource::setInput(PhOrbbecInput input) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->source.input == input)
      return;
    _impl->source.input = input;
  }
  restartCamera();
  notifyPropertyChanged("input");
}

std::string PhOrbbecDeviceResource::getAddress() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->source.address;
}
void PhOrbbecDeviceResource::setAddress(const std::string &address) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->source.address == address)
      return;
    _impl->source.address = address;
  }
  restartCamera();
  notifyPropertyChanged("address");
}

std::string PhOrbbecDeviceResource::getRecordingPath() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->source.recordingPath;
}
void PhOrbbecDeviceResource::setRecordingPath(const std::string &path) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->source.recordingPath == path)
      return;
    _impl->source.recordingPath = path;
  }
  restartCamera();
  notifyPropertyChanged("recordingPath");
}

bool PhOrbbecDeviceResource::getRecordingRepeat() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->source.recordingRepeat;
}
void PhOrbbecDeviceResource::setRecordingRepeat(bool repeat) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->source.recordingRepeat == repeat)
      return;
    _impl->source.recordingRepeat = repeat;
  }
  restartCamera();
  notifyPropertyChanged("recordingRepeat");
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
      .base_class<PhDepthCameraResource>()
      .type_meta(PhMeta::Category, "Device")
      // A picture to preview live, and so a source for a Media Player.
      .type_meta(PhMeta::AssetPreview, "media")
      .property("input", &PhOrbbecDeviceResource::getInput,
                &PhOrbbecDeviceResource::setInput)
      .meta(PhMeta::Description,
            "A camera on USB or the network, or a .bag recorded from one.")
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
      .meta(PhMeta::Description, "Play the recording again when it ends.");
}
