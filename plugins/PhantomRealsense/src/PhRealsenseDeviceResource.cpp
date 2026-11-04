#include "PhRealsenseDeviceResource.hpp"
#include "PhDepthCamera.hpp"
#include "PhRealsenseRegistration.hpp"
#include <PhImage.hpp>
#include <PhLog.hpp>
#include <PhReflection.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <librealsense2/rs.hpp>
#include <mutex>
#include <optional>
#include <thread>

namespace {

using Config = PhDepthCameraConfig;
using ImagePool = PhDepthCameraImagePool;
using Mode = PhDepthCameraMode;
using Sensors = PhDepthCameraSensors;

// What a driver applies to a running camera, without restarting it.
struct Options {
  bool emitterEnabled = true;
  float laserPower = 150.0f;
  // The colour camera keeps its frame rate in the dark rather than slowing to
  // expose longer (RS2_OPTION_AUTO_EXPOSURE_PRIORITY off).
  bool steadyColorRate = true;
};

std::string infoOf(const rs2::device &device, rs2_camera_info info) {
  return device.supports(info) ? device.get_info(info) : std::string();
}

std::string infoOf(const rs2::sensor &sensor, rs2_camera_info info) {
  return sensor.supports(info) ? sensor.get_info(info) : std::string();
}

PhSensorDistortion toDistortion(rs2_distortion model) {
  switch (model) {
  case RS2_DISTORTION_BROWN_CONRADY:
  case RS2_DISTORTION_MODIFIED_BROWN_CONRADY:
    return PhSensorDistortion::BrownConrady;
  case RS2_DISTORTION_INVERSE_BROWN_CONRADY:
    return PhSensorDistortion::InverseBrownConrady;
  case RS2_DISTORTION_KANNALA_BRANDT4:
    return PhSensorDistortion::KannalaBrandt4;
  default:
    return PhSensorDistortion::None;
  }
}

PhSensorIntrinsics intrinsicsOf(const rs2::frame &frame) {
  const rs2_intrinsics in =
      frame.get_profile().as<rs2::video_stream_profile>().get_intrinsics();
  PhSensorIntrinsics k;
  k.width = in.width;
  k.height = in.height;
  k.fx = in.fx;
  k.fy = in.fy;
  k.cx = in.ppx;
  k.cy = in.ppy;
  k.distortion = toDistortion(in.model);
  std::copy(std::begin(in.coeffs), std::end(in.coeffs), k.coeffs.begin());
  return k;
}

// librealsense stores rotation column-major: to = R * from + t.
PhMatrix4f toMatrix(const rs2_extrinsics &e) {
  PhMatrix4f m = PhMatrix4f::Identity();
  for (int row = 0; row < 3; ++row) {
    for (int col = 0; col < 3; ++col)
      m(row, col) = e.rotation[col * 3 + row];
    m(row, 3) = e.translation[row];
  }
  return m;
}

PhSensorStamp stampOf(const rs2::frame &frame) {
  PhSensorStamp stamp;
  stamp.sequence = frame.get_frame_number();
  stamp.deviceTimeNs = static_cast<int64_t>(frame.get_timestamp() * 1e6);
  return stamp;
}

std::shared_ptr<PhImage> copyImage(const rs2::video_frame &frame,
                                   PhPixelFormat format, ImagePool &pool) {
  const int w = frame.get_width();
  const int h = frame.get_height();
  auto image = pool.acquire(w, h, format);
  const size_t rowBytes = phImageRowBytes(w, format);
  const auto *src = static_cast<const uint8_t *>(frame.get_data());
  const int stride = frame.get_stride_in_bytes();
  if (static_cast<size_t>(stride) == rowBytes)
    std::memcpy(image->data(), src, rowBytes * h);
  else
    for (int y = 0; y < h; ++y)
      std::memcpy(image->data() + y * rowBytes, src + y * stride, rowBytes);
  return image;
}

std::shared_ptr<PhImage> depthImage(const rs2::depth_frame &frame, float scale,
                                    ImagePool &pool) {
  const int w = frame.get_width();
  const int h = frame.get_height();
  auto image = pool.acquire(w, h, PhPixelFormat::R32F);
  auto *dst = reinterpret_cast<float *>(image->data());
  const auto *src = static_cast<const uint8_t *>(frame.get_data());
  const int stride = frame.get_stride_in_bytes();
  for (int y = 0; y < h; ++y) {
    const auto *row = reinterpret_cast<const uint16_t *>(src + y * stride);
    for (int x = 0; x < w; ++x)
      dst[y * w + x] = static_cast<float>(row[x]) * scale;
  }
  return image;
}

std::optional<rs2::device> findDevice(rs2::context &context,
                                      const std::string &serial) {
  for (auto &&device : context.query_devices()) {
    const std::string found = infoOf(device, RS2_CAMERA_INFO_SERIAL_NUMBER);
    if (found.empty())
      continue;
    if (serial.empty()) {
      // The first camera nobody else here is streaming.
      if (!phDepthCameraIsClaimed(found))
        return device;
    } else if (found == serial) {
      return device;
    }
  }
  return std::nullopt;
}

bool hasStream(const rs2::device &device, rs2_stream stream, int index) {
  for (auto &&sensor : device.query_sensors())
    for (auto &&profile : sensor.get_stream_profiles())
      if (profile.stream_type() == stream &&
          (index < 0 || profile.stream_index() == index))
        return true;
  return false;
}

// The modes a camera offers for one stream in one format.
std::vector<Mode> modesOf(const rs2::device &device, rs2_stream stream,
                          int index, rs2_format format) {
  std::vector<Mode> modes;
  for (auto &&sensor : device.query_sensors())
    for (auto &&profile : sensor.get_stream_profiles()) {
      if (profile.stream_type() != stream || profile.format() != format ||
          (index >= 0 && profile.stream_index() != index))
        continue;
      auto video = profile.as<rs2::video_stream_profile>();
      if (!video)
        continue;
      const Mode mode{video.width(), video.height(), video.fps()};
      if (std::ranges::find(modes, mode) == modes.end())
        modes.push_back(mode);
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
  static std::unique_ptr<Session> start(rs2::context &context,
                                        const Config &config,
                                        const Sensors &sensors,
                                        std::string &why) {
    auto device = findDevice(context, config.serial);
    if (!device) {
      why = config.serial.empty() ? "no camera connected"
                                  : config.serial + " is not connected";
      return nullptr;
    }
    const std::string serial = infoOf(*device, RS2_CAMERA_INFO_SERIAL_NUMBER);
    if (!phDepthCameraClaim(serial)) {
      why = serial + " is already driven by another asset";
      return nullptr;
    }
    auto session = std::unique_ptr<Session>(
        new Session(serial, infoOf(*device, RS2_CAMERA_INFO_NAME), sensors));
    if (!session->open(context, *device, config, why))
      return nullptr; // the destructor gives the claim back
    return session;
  }

  ~Session() override {
    if (_pipeline) {
      try {
        _pipeline->stop();
      } catch (const rs2::error &e) {
        PH_LOG_WARN("realsense: {} failed to stop: {}", _serial, e.what());
      }
    }
    phDepthCameraRelease(_serial);
  }

  const std::string &serial() const override { return _serial; }
  const std::string &name() const override { return _name; }

  // One frame set, published. False when none arrived in `timeout`.
  bool pump(std::chrono::milliseconds timeout) override {
    if (!_hasVideo) {
      // Motion only: the IMU publishes from its own callback.
      std::this_thread::sleep_for(timeout);
      std::lock_guard<std::mutex> lock(_motionMutex);
      const bool arrived = _motionCount != _motionSeen;
      _motionSeen = _motionCount;
      return arrived;
    }
    rs2::frame frame;
    if (!_queue.try_wait_for_frame(&frame,
                                   static_cast<unsigned>(timeout.count())))
      return false;
    rs2::frameset set = frame.as<rs2::frameset>();
    if (!set)
      return false;
    publish(set);
    return true;
  }

  void apply(const Options &options) {
    try {
      rs2::context context;
      auto device = findDevice(context, _serial);
      if (!device)
        return;
      for (auto &&sensor : device->query_sensors()) {
        // Only the colour sensor has it. Left on, a dim room drops colour to
        // a third of depth's rate, and every frame set between pairs new depth
        // with an old picture.
        if (sensor.supports(RS2_OPTION_AUTO_EXPOSURE_PRIORITY))
          sensor.set_option(RS2_OPTION_AUTO_EXPOSURE_PRIORITY,
                            options.steadyColorRate ? 0.0f : 1.0f);
        if (sensor.supports(RS2_OPTION_EMITTER_ENABLED))
          sensor.set_option(RS2_OPTION_EMITTER_ENABLED,
                            options.emitterEnabled ? 1.0f : 0.0f);
        if (options.emitterEnabled && sensor.supports(RS2_OPTION_LASER_POWER)) {
          const rs2::option_range range =
              sensor.get_option_range(RS2_OPTION_LASER_POWER);
          float power = std::clamp(options.laserPower, range.min, range.max);
          if (range.step > 0.0f)
            power = range.min +
                    std::round((power - range.min) / range.step) * range.step;
          sensor.set_option(RS2_OPTION_LASER_POWER, power);
        }
      }
    } catch (const rs2::error &e) {
      PH_LOG_WARN("realsense: {} could not apply settings: {}", _serial,
                  e.what());
    }
  }

private:
  Session(std::string serial, std::string name, const Sensors &sensors)
      : _serial(std::move(serial)), _name(std::move(name)), _sensors(sensors) {}

  bool open(rs2::context &context, const rs2::device &device,
            const Config &config, std::string &why) {
    try {
      // Only what the camera has: a D415 asked for an IMU still gives depth.
      struct Request {
        rs2_stream stream;
        int index;
        rs2_format format;
        Mode mode;
      };
      std::vector<Request> requests;
      auto want = [&](bool enabled, rs2_stream stream, int index,
                      rs2_format format, const Mode &mode) {
        if (enabled && hasStream(device, stream, index))
          requests.push_back({stream, index, format, mode});
      };
      want(_sensors.color != nullptr, RS2_STREAM_COLOR, -1, RS2_FORMAT_RGB8,
           config.colorMode);
      want(_sensors.depth != nullptr, RS2_STREAM_DEPTH, -1, RS2_FORMAT_Z16,
           config.depthMode);
      want(_sensors.infrared1 != nullptr, RS2_STREAM_INFRARED, 1, RS2_FORMAT_Y8,
           config.depthMode);
      want(_sensors.infrared2 != nullptr, RS2_STREAM_INFRARED, 2, RS2_FORMAT_Y8,
           config.depthMode);
      want(_sensors.imu != nullptr, RS2_STREAM_ACCEL, -1,
           RS2_FORMAT_MOTION_XYZ32F, {});
      want(_sensors.imu != nullptr, RS2_STREAM_GYRO, -1,
           RS2_FORMAT_MOTION_XYZ32F, {});
      if (requests.empty()) {
        why = _serial + " has none of the streams asked for";
        return false;
      }

      // The profile as asked; failing that, the camera's defaults. Zero size
      // or rate reads as "any" to librealsense.
      rs2::pipeline pipeline(context);
      auto build = [&](bool exact) {
        rs2::config cfg;
        cfg.enable_device(_serial);
        for (const auto &r : requests) {
          const Mode mode = exact ? r.mode : Mode{};
          cfg.enable_stream(r.stream, r.index, mode.width, mode.height,
                            r.format, mode.fps);
        }
        return cfg;
      };
      rs2::config cfg = build(true);
      if (!cfg.can_resolve(pipeline)) {
        PH_LOG_WARN("realsense: {} cannot run the requested profile -- using "
                    "its defaults",
                    _serial);
        cfg = build(false);
        if (!cfg.can_resolve(pipeline)) {
          why = _serial + " cannot run these streams together";
          return false;
        }
      }

      // Metres per Z16 step: 0.001 on most D400s, but a setting.
      for (auto &&sensor : device.query_sensors())
        if (auto depthSensor = sensor.as<rs2::depth_sensor>())
          _depthScale = depthSensor.get_depth_scale();

      rs2::frame_queue queue = _queue;
      rs2::pipeline_profile profile =
          pipeline.start(cfg, [this, queue](rs2::frame frame) mutable {
            if (frame.is<rs2::frameset>())
              queue.enqueue(frame);
            else if (auto motion = frame.as<rs2::motion_frame>())
              onMotion(motion);
          });
      _pipeline = pipeline;

      placeSensors(profile, config);
      for (auto &&stream : profile.get_streams())
        if (stream.is<rs2::video_stream_profile>())
          _hasVideo = true;

      const bool colorAndDepth = _sensors.depth && _sensors.color &&
                                 hasStream(device, RS2_STREAM_COLOR, -1) &&
                                 hasStream(device, RS2_STREAM_DEPTH, -1);
      _alignToColor = colorAndDepth && config.alignDepthToColor;
      _registerColor = colorAndDepth && !_alignToColor && config.registerColor;
      if (_alignToColor) {
        _align.emplace(RS2_STREAM_COLOR);
      } else if (_registerColor) {
        std::optional<rs2::video_stream_profile> depthProfile, colorProfile;
        for (auto &&stream : profile.get_streams()) {
          if (stream.stream_type() == RS2_STREAM_DEPTH)
            depthProfile = stream.as<rs2::video_stream_profile>();
          else if (stream.stream_type() == RS2_STREAM_COLOR)
            colorProfile = stream.as<rs2::video_stream_profile>();
        }
        if (depthProfile && colorProfile)
          _registration =
              PhRealsenseColorRegistration::make(*depthProfile, *colorProfile);
        if (!_registration)
          _align.emplace(RS2_STREAM_DEPTH);
      }
      return true;
    } catch (const rs2::error &e) {
      why = _serial + " failed to start: " + e.what();
      return false;
    }
  }

  // Each sensor's pose in the depth imager's frame, from the camera's own
  // calibration. Without depth, the first stream is the reference.
  void placeSensors(const rs2::pipeline_profile &profile,
                    const Config &config) {
    std::vector<rs2::stream_profile> streams = profile.get_streams();
    if (streams.empty())
      return;
    rs2::stream_profile reference = streams.front();
    for (auto &&stream : streams)
      if (stream.stream_type() == RS2_STREAM_DEPTH)
        reference = stream;

    auto poseOf = [&](rs2_stream type, int index) -> std::optional<PhMatrix4f> {
      for (auto &&stream : streams) {
        if (stream.stream_type() != type ||
            (index >= 0 && stream.stream_index() != index))
          continue;
        try {
          return toMatrix(stream.get_extrinsics_to(reference));
        } catch (const rs2::error &) {
          return PhMatrix4f::Identity(); // not calibrated against depth
        }
      }
      return std::nullopt;
    };
    if (auto pose = poseOf(RS2_STREAM_COLOR, -1); pose && _sensors.color)
      _sensors.color->setToDevice(*pose);
    if (auto pose = poseOf(RS2_STREAM_INFRARED, 1); pose && _sensors.infrared1)
      _sensors.infrared1->setToDevice(*pose);
    if (auto pose = poseOf(RS2_STREAM_INFRARED, 2); pose && _sensors.infrared2)
      _sensors.infrared2->setToDevice(*pose);
    if (auto pose = poseOf(RS2_STREAM_GYRO, -1); pose && _sensors.imu)
      _sensors.imu->setToDevice(*pose);
    if (_sensors.depth) {
      // Depth aligned to colour sits on the colour grid, so in its frame.
      auto colorPose = poseOf(RS2_STREAM_COLOR, -1);
      _sensors.depth->setToDevice(config.alignDepthToColor && colorPose
                                      ? *colorPose
                                      : PhMatrix4f::Identity());
    }
  }

  void publish(const rs2::frameset &set) {
    std::shared_ptr<const PhImage> colorImage;
    if (auto color = set.get_color_frame()) {
      colorImage = copyImage(color, PhPixelFormat::RGB8, _colorPool);
      if (_sensors.color) {
        PhCameraFrame frame;
        frame.stamp = stampOf(color);
        frame.image = colorImage;
        frame.intrinsics = intrinsicsOf(color);
        _sensors.color->publish(std::move(frame));
      }
    }
    auto publishInfrared = [&](int index,
                               const std::shared_ptr<PhCameraSensor> &sensor,
                               ImagePool &pool) {
      if (!sensor)
        return;
      if (auto infrared = set.get_infrared_frame(index)) {
        PhCameraFrame frame;
        frame.stamp = stampOf(infrared);
        frame.image = copyImage(infrared, PhPixelFormat::R8, pool);
        frame.intrinsics = intrinsicsOf(infrared);
        sensor->publish(std::move(frame));
      }
    };
    publishInfrared(1, _sensors.infrared1, _infraredPools[0]);
    publishInfrared(2, _sensors.infrared2, _infraredPools[1]);

    rs2::depth_frame rawDepth = set.get_depth_frame();
    if (!_sensors.depth || !rawDepth)
      return;
    PhDepthFrame frame;
    frame.stamp = stampOf(rawDepth);
    frame.intrinsics = intrinsicsOf(rawDepth);

    // A frame set whose colour is the one the last set had: the colour camera
    // fell behind (librealsense pairs new depth with the latest picture it
    // has). That picture does not show what this depth measured, so it is
    // not put on it -- the depth goes out alone.
    rs2::video_frame freshColor = set.get_color_frame();
    if (freshColor) {
      const unsigned long long number = freshColor.get_frame_number();
      if (number == _lastRegisteredColor)
        freshColor = rs2::video_frame(rs2::frame());
      else
        _lastRegisteredColor = number;
    }

    // Registered in the pass that converts depth: no second frame set, and
    // less than half of what rs2::align takes for the same picture.
    if (_registration) {
      if (auto color = freshColor) {
        const int w = rawDepth.get_width(), h = rawDepth.get_height();
        auto metres = _depthPool.acquire(w, h, PhPixelFormat::R32F);
        auto registered = _registeredPool.acquire(w, h, PhPixelFormat::RGB8);
        if (_registration->process(rawDepth, color, _depthScale, *metres,
                                   *registered)) {
          frame.depth = std::move(metres);
          frame.color = std::move(registered);
          _sensors.depth->publish(std::move(frame));
          return;
        }
      }
    }

    rs2::frameset aligned = _align ? _align->process(set) : set;
    rs2::depth_frame depth = aligned.get_depth_frame();
    if (!depth)
      return;
    frame.stamp = stampOf(depth);
    frame.depth = depthImage(depth, _depthScale, _depthPool);
    frame.intrinsics = intrinsicsOf(depth);
    if (_alignToColor)
      frame.color = colorImage; // depth is on the colour grid now
    else if (_registerColor && freshColor)
      if (auto color = aligned.get_color_frame())
        frame.color = copyImage(color, PhPixelFormat::RGB8, _registeredPool);
    _sensors.depth->publish(std::move(frame));
  }

  // On librealsense's thread. Accelerometer and gyroscope arrive separately;
  // each sample carries the other's last value alongside.
  void onMotion(const rs2::motion_frame &motion) {
    if (!_sensors.imu)
      return;
    const rs2_vector v = motion.get_motion_data();
    PhImuFrame frame;
    {
      std::lock_guard<std::mutex> lock(_motionMutex);
      if (motion.get_profile().stream_type() == RS2_STREAM_ACCEL) {
        _accel = PhVector3f(v.x, v.y, v.z);
        frame.hasAccel = true;
      } else {
        _gyro = PhVector3f(v.x, v.y, v.z);
        frame.hasGyro = true;
      }
      frame.accel = _accel;
      frame.gyro = _gyro;
      ++_motionCount;
    }
    frame.stamp = stampOf(motion);
    _sensors.imu->publish(std::move(frame));
  }

  std::string _serial;
  std::string _name;
  Sensors _sensors;
  std::optional<rs2::pipeline> _pipeline;
  rs2::frame_queue _queue{2, true};
  std::optional<rs2::align> _align;
  // Colour onto the depth grid without rs2::align, when the lenses allow.
  std::optional<PhRealsenseColorRegistration> _registration;
  bool _alignToColor = false;
  bool _registerColor = false;
  // The colour frame last put on depth, to tell a repeated one.
  unsigned long long _lastRegisteredColor = ~0ULL;
  bool _hasVideo = false;
  float _depthScale = 0.0f;

  // One per kind of picture this driver hands out.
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

struct PhRealsenseDeviceResource::Impl {
  mutable std::mutex mutex;
  Options options;
  // Made on the driver thread when a camera is first wanted: making one starts
  // the SDK's device watcher, so not once per retry.
  std::optional<rs2::context> context;
};

PhRealsenseDeviceResource::PhRealsenseDeviceResource()
    : _impl(std::make_unique<Impl>()) {}

PhRealsenseDeviceResource::~PhRealsenseDeviceResource() { stopCamera(); }

void PhRealsenseDeviceResource::stopAll() {
  PhDepthCameraResource::stopAll([](PhDepthCameraResource &camera) {
    return dynamic_cast<PhRealsenseDeviceResource *>(&camera) != nullptr;
  });
}

void PhRealsenseDeviceResource::onDisable() {
  PhDepthCameraResource::onDisable();
  _impl->context.reset();
}

std::vector<PhDepthCameraInfo> PhRealsenseDeviceResource::listCameras() const {
  std::vector<PhDepthCameraInfo> cameras;
  rs2::context context;
  for (auto &&device : context.query_devices()) {
    PhDepthCameraInfo camera;
    camera.serial = infoOf(device, RS2_CAMERA_INFO_SERIAL_NUMBER);
    if (camera.serial.empty())
      continue;
    camera.name = infoOf(device, RS2_CAMERA_INFO_NAME);
    camera.depthModes = modesOf(device, RS2_STREAM_DEPTH, -1, RS2_FORMAT_Z16);
    camera.infraredModes =
        modesOf(device, RS2_STREAM_INFRARED, 1, RS2_FORMAT_Y8);
    camera.colorModes = modesOf(device, RS2_STREAM_COLOR, -1, RS2_FORMAT_RGB8);
    cameras.push_back(std::move(camera));
  }
  return cameras;
}

std::unique_ptr<PhDepthCamera>
PhRealsenseDeviceResource::openCamera(const PhDepthCameraConfig &config,
                                      const PhDepthCameraSensors &sensors,
                                      std::string &why) {
  if (!_impl->context)
    _impl->context.emplace();
  return Session::start(*_impl->context, config, sensors, why);
}

void PhRealsenseDeviceResource::applyLiveSettings(PhDepthCamera &camera) {
  Options options;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    options = _impl->options;
  }
  static_cast<Session &>(camera).apply(options);
}

bool PhRealsenseDeviceResource::getEmitterEnabled() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->options.emitterEnabled;
}

void PhRealsenseDeviceResource::setEmitterEnabled(bool enabled) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->options.emitterEnabled == enabled)
      return;
    _impl->options.emitterEnabled = enabled;
  }
  liveSettingsChanged();
  notifyPropertyChanged("emitterEnabled");
}

bool PhRealsenseDeviceResource::getSteadyColorRate() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->options.steadyColorRate;
}

void PhRealsenseDeviceResource::setSteadyColorRate(bool steady) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->options.steadyColorRate == steady)
      return;
    _impl->options.steadyColorRate = steady;
  }
  liveSettingsChanged();
  notifyPropertyChanged("steadyColorRate");
}

float PhRealsenseDeviceResource::getLaserPower() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->options.laserPower;
}

void PhRealsenseDeviceResource::setLaserPower(float milliwatts) {
  milliwatts = std::max(0.0f, milliwatts);
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->options.laserPower == milliwatts)
      return;
    _impl->options.laserPower = milliwatts;
  }
  liveSettingsChanged();
  notifyPropertyChanged("laserPower");
}

PH_REGISTRATION {
  PhType<PhRealsenseDeviceResource>("RealsenseDeviceResource")
      .module("Realsense")
      .constructor<>()
      .base_class<PhDepthCameraResource>()
      .type_meta(PhMeta::Category, "Device")
      // A picture to preview live, and so a source for a Media Player.
      .type_meta(PhMeta::AssetPreview, "media")
      .property("emitterEnabled", &PhRealsenseDeviceResource::getEmitterEnabled,
                &PhRealsenseDeviceResource::setEmitterEnabled)
      .property("laserPower", &PhRealsenseDeviceResource::getLaserPower,
                &PhRealsenseDeviceResource::setLaserPower)
      .property("steadyColorRate",
                &PhRealsenseDeviceResource::getSteadyColorRate,
                &PhRealsenseDeviceResource::setSteadyColorRate)
      .meta(PhMeta::Description,
            "Keep the colour camera at its frame rate in a dim room, rather "
            "than letting it slow down to expose longer. Off, colour can fall "
            "to a third of depth's rate and lag behind it.");
}
