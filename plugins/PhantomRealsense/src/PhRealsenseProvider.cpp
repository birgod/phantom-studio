#include "PhRealsenseProvider.hpp"
#include <PhImage.hpp>
#include <PhLog.hpp>
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <librealsense2/rs.hpp>
#include <map>
#include <mutex>
#include <optional>

namespace {

// librealsense numbers infrared imagers from 1 (left) and the rest from 0 or
// "any" (-1); the engine numbers every kind from 0.
struct StreamKey {
  rs2_stream stream = RS2_STREAM_ANY;
  int index = -1;
  rs2_format format = RS2_FORMAT_ANY;
};

std::optional<StreamKey> toRealsense(PhSensorStreamKind kind, int index) {
  switch (kind) {
  case PhSensorStreamKind::Color:
    return StreamKey{RS2_STREAM_COLOR, -1, RS2_FORMAT_RGB8};
  case PhSensorStreamKind::Depth:
    return StreamKey{RS2_STREAM_DEPTH, -1, RS2_FORMAT_Z16};
  case PhSensorStreamKind::Infrared:
    return StreamKey{RS2_STREAM_INFRARED, index + 1, RS2_FORMAT_Y8};
  case PhSensorStreamKind::Accel:
    return StreamKey{RS2_STREAM_ACCEL, -1, RS2_FORMAT_MOTION_XYZ32F};
  case PhSensorStreamKind::Gyro:
    return StreamKey{RS2_STREAM_GYRO, -1, RS2_FORMAT_MOTION_XYZ32F};
  default:
    return std::nullopt;
  }
}

std::optional<std::pair<PhSensorStreamKind, int>>
fromRealsense(rs2_stream stream, int index) {
  switch (stream) {
  case RS2_STREAM_COLOR:
    return std::pair{PhSensorStreamKind::Color, 0};
  case RS2_STREAM_DEPTH:
    return std::pair{PhSensorStreamKind::Depth, 0};
  case RS2_STREAM_INFRARED:
    return std::pair{PhSensorStreamKind::Infrared, std::max(0, index - 1)};
  case RS2_STREAM_ACCEL:
    return std::pair{PhSensorStreamKind::Accel, 0};
  case RS2_STREAM_GYRO:
    return std::pair{PhSensorStreamKind::Gyro, 0};
  default:
    return std::nullopt;
  }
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

PhSensorIntrinsics toIntrinsics(const rs2_intrinsics &in) {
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

std::string infoOf(const rs2::device &device, rs2_camera_info info) {
  return device.supports(info) ? device.get_info(info) : std::string();
}

std::string infoOf(const rs2::sensor &sensor, rs2_camera_info info) {
  return sensor.supports(info) ? sensor.get_info(info) : std::string();
}

std::optional<rs2::device> findDevice(rs2::context &context,
                                      const std::string &serial) {
  for (auto &&device : context.query_devices())
    if (infoOf(device, RS2_CAMERA_INFO_SERIAL_NUMBER) == serial)
      return device;
  return std::nullopt;
}

std::vector<PhSensorStreamInfo> streamsOf(const rs2::device &device) {
  std::vector<PhSensorStreamInfo> streams;
  for (auto &&sensor : device.query_sensors()) {
    for (auto &&profile : sensor.get_stream_profiles()) {
      const auto kind =
          fromRealsense(profile.stream_type(), profile.stream_index());
      if (!kind)
        continue;
      const bool known =
          std::ranges::any_of(streams, [&](const PhSensorStreamInfo &s) {
            return s.kind == kind->first && s.index == kind->second;
          });
      if (!known)
        streams.push_back({kind->first, kind->second, profile.stream_name()});
    }
  }
  return streams;
}

template <typename T> std::shared_ptr<PhImage>
copyPlane(const rs2::video_frame &frame, PhPixelFormat format) {
  const int w = frame.get_width();
  const int h = frame.get_height();
  auto image = std::make_shared<PhImage>(w, h, format);
  const size_t rowBytes = static_cast<size_t>(w) * sizeof(T) *
                          static_cast<size_t>(phChannelCount(format));
  const auto *src = static_cast<const uint8_t *>(frame.get_data());
  const int stride = frame.get_stride_in_bytes();
  for (int y = 0; y < h; ++y)
    std::memcpy(image->data() + y * rowBytes, src + y * stride, rowBytes);
  return image;
}

class PhRealsenseDevice : public PhSensorDevice {
public:
  PhRealsenseDevice(rs2::context context, std::string serial)
      : _context(std::move(context)), _serial(std::move(serial)) {}

  ~PhRealsenseDevice() override { stop(); }

  bool start(const PhSensorConfig &config) override {
    try {
      auto device = findDevice(_context, _serial);
      if (!device)
        return false;
      const std::vector<PhSensorStreamInfo> offered = streamsOf(*device);

      // Only what the camera has: a D415 asked for gyro still gives depth.
      std::vector<std::pair<PhSensorStreamRequest, StreamKey>> requests;
      for (const auto &request : config.streams) {
        const bool has =
            std::ranges::any_of(offered, [&](const PhSensorStreamInfo &s) {
              return s.kind == request.kind && s.index == request.index;
            });
        const auto key = toRealsense(request.kind, request.index);
        if (has && key)
          requests.emplace_back(request, *key);
      }
      if (requests.empty())
        return false;

      // The profile as asked; failing that, any profile of each stream.
      // librealsense reads a zero size or rate as "any".
      rs2::pipeline pipeline(_context);
      auto build = [&](bool exact) {
        rs2::config cfg;
        cfg.enable_device(_serial);
        for (const auto &[request, key] : requests) {
          const bool motion =
              key.stream == RS2_STREAM_ACCEL || key.stream == RS2_STREAM_GYRO;
          if (motion || !exact)
            cfg.enable_stream(key.stream, key.index, 0, 0, key.format, 0);
          else
            cfg.enable_stream(key.stream, key.index, request.width,
                              request.height, key.format, request.fps);
        }
        return cfg;
      };
      rs2::config cfg = build(true);
      if (!cfg.can_resolve(pipeline)) {
        PH_LOG_WARN("realsense: {} cannot run the requested profile -- using "
                    "its defaults",
                    _serial);
        cfg = build(false);
        if (!cfg.can_resolve(pipeline))
          return false;
      }

      // Metres per Z16 step: 0.001 on most D400s, but a setting, not a given.
      _depthScale = 0.0f;
      for (auto &&sensor : device->query_sensors())
        if (auto depthSensor = sensor.as<rs2::depth_sensor>())
          _depthScale = depthSensor.get_depth_scale();

      _videoQueue = rs2::frame_queue(2, true);
      {
        std::lock_guard<std::mutex> lock(_motionMutex);
        _accel.reset();
        _gyro.reset();
        _motionSerial = 0;
      }
      rs2::frame_queue queue = _videoQueue;
      rs2::pipeline_profile profile =
          pipeline.start(cfg, [this, queue](rs2::frame frame) mutable {
            if (frame.is<rs2::frameset>()) {
              queue.enqueue(frame);
              return;
            }
            if (auto motion = frame.as<rs2::motion_frame>())
              onMotion(motion);
          });
      _pipeline = pipeline;

      // Calibration: each stream's pose in the depth stream's frame.
      _toDevice.clear();
      _hasVideo = false;
      std::optional<rs2::stream_profile> reference;
      for (auto &&stream : profile.get_streams())
        if (stream.stream_type() == RS2_STREAM_DEPTH)
          reference = stream;
      for (auto &&stream : profile.get_streams()) {
        const auto kind =
            fromRealsense(stream.stream_type(), stream.stream_index());
        if (!kind)
          continue;
        if (stream.is<rs2::video_stream_profile>())
          _hasVideo = true;
        PhMatrix4f toDevice = PhMatrix4f::Identity();
        if (reference) {
          try {
            toDevice = toMatrix(stream.get_extrinsics_to(*reference));
          } catch (const rs2::error &) {
            // Not calibrated against depth (some motion modules): identity.
          }
        }
        _toDevice[*kind] = toDevice;
      }

      const bool both = std::ranges::any_of(requests, [](const auto &r) {
                          return r.second.stream == RS2_STREAM_COLOR;
                        }) &&
                        std::ranges::any_of(requests, [](const auto &r) {
                          return r.second.stream == RS2_STREAM_DEPTH;
                        });
      _align.reset();
      if (config.alignDepthToColor && both)
        _align.emplace(RS2_STREAM_COLOR);
      _motionSeen = 0;
      return true;
    } catch (const rs2::error &e) {
      PH_LOG_WARN("realsense: {} failed to start: {}", _serial, e.what());
      _pipeline.reset();
      return false;
    }
  }

  void stop() override {
    if (!_pipeline)
      return;
    try {
      _pipeline->stop();
    } catch (const rs2::error &e) {
      PH_LOG_WARN("realsense: {} failed to stop: {}", _serial, e.what());
    }
    _pipeline.reset();
    _align.reset();
  }

  bool waitFrames(std::chrono::milliseconds timeout,
                  PhSensorFrameSet &frames) override {
    if (!_pipeline)
      return false;
    try {
      if (_hasVideo) {
        rs2::frame frame;
        if (!_videoQueue.try_wait_for_frame(
                &frame, static_cast<unsigned int>(timeout.count())))
          return false;
        rs2::frameset set = frame.as<rs2::frameset>();
        if (!set)
          return false;
        if (_align) {
          set = _align->process(set);
          frames.depthAlignedToColor = true;
        }
        addVideo(set, frames);
        addMotion(frames, false);
        return true;
      }
      // Motion only: paced by the IMU itself.
      return addMotion(frames, true, timeout);
    } catch (const rs2::error &e) {
      PH_LOG_WARN("realsense: {} dropped a frame: {}", _serial, e.what());
      return false;
    }
  }

  std::vector<PhSensorOption> options() override {
    std::vector<PhSensorOption> options;
    try {
      auto device = findDevice(_context, _serial);
      if (!device)
        return options;
      for (auto &&sensor : device->query_sensors()) {
        const std::string sensorName = infoOf(sensor, RS2_CAMERA_INFO_NAME);
        for (rs2_option option : sensor.get_supported_options()) {
          try {
            const rs2::option_range range = sensor.get_option_range(option);
            PhSensorOption entry;
            entry.name = sensorName + "/" + sensor.get_option_name(option);
            if (const char *description =
                    sensor.get_option_description(option))
              entry.description = description;
            entry.value = sensor.get_option(option);
            entry.min = range.min;
            entry.max = range.max;
            entry.step = range.step;
            entry.defaultValue = range.def;
            entry.readOnly = sensor.is_option_read_only(option);
            options.push_back(std::move(entry));
          } catch (const rs2::error &) {
            // Some options cannot be read in the current state (an exposure
            // while auto exposure is on): leave them out rather than lie.
          }
        }
      }
    } catch (const rs2::error &e) {
      PH_LOG_WARN("realsense: {} options unavailable: {}", _serial, e.what());
    }
    return options;
  }

  bool setOption(const std::string &name, float value) override {
    const size_t slash = name.find('/');
    if (slash == std::string::npos)
      return false;
    const std::string sensorName = name.substr(0, slash);
    const std::string optionName = name.substr(slash + 1);
    try {
      auto device = findDevice(_context, _serial);
      if (!device)
        return false;
      for (auto &&sensor : device->query_sensors()) {
        if (infoOf(sensor, RS2_CAMERA_INFO_NAME) != sensorName)
          continue;
        for (rs2_option option : sensor.get_supported_options()) {
          if (optionName != sensor.get_option_name(option))
            continue;
          sensor.set_option(option, value);
          return true;
        }
      }
    } catch (const rs2::error &e) {
      PH_LOG_WARN("realsense: {} could not set '{}': {}", _serial, name,
                  e.what());
    }
    return false;
  }

private:
  struct MotionSample {
    std::vector<float> values;
    int64_t deviceTimeNs = 0;
    uint64_t sequence = 0;
  };

  // On librealsense's thread.
  void onMotion(const rs2::motion_frame &motion) {
    const rs2_vector v = motion.get_motion_data();
    MotionSample sample{{v.x, v.y, v.z},
                        static_cast<int64_t>(motion.get_timestamp() * 1e6),
                        motion.get_frame_number()};
    {
      std::lock_guard<std::mutex> lock(_motionMutex);
      if (motion.get_profile().stream_type() == RS2_STREAM_ACCEL)
        _accel = std::move(sample);
      else
        _gyro = std::move(sample);
      ++_motionSerial;
    }
    _motionArrived.notify_all();
  }

  // The newest IMU samples onto `frames`. With `wait`, blocks for one newer
  // than the last delivered.
  bool addMotion(PhSensorFrameSet &frames, bool wait,
                 std::chrono::milliseconds timeout = {}) {
    std::unique_lock<std::mutex> lock(_motionMutex);
    if (wait && !_motionArrived.wait_for(lock, timeout, [&] {
          return _motionSerial != _motionSeen;
        }))
      return false;
    _motionSeen = _motionSerial;
    auto add = [&](const std::optional<MotionSample> &sample,
                   PhSensorStreamKind kind) {
      if (!sample)
        return;
      PhSensorFrame frame;
      frame.kind = kind;
      frame.values = sample->values;
      frame.deviceTimeNs = sample->deviceTimeNs;
      frame.sequence = sample->sequence;
      frame.toDevice = toDeviceOf(kind, 0);
      frames.frames.push_back(std::move(frame));
    };
    add(_accel, PhSensorStreamKind::Accel);
    add(_gyro, PhSensorStreamKind::Gyro);
    return !frames.frames.empty();
  }

  void addVideo(const rs2::frameset &set, PhSensorFrameSet &frames) {
    for (auto &&frame : set) {
      auto video = frame.as<rs2::video_frame>();
      if (!video)
        continue;
      const rs2::stream_profile profile = frame.get_profile();
      const auto kind =
          fromRealsense(profile.stream_type(), profile.stream_index());
      if (!kind)
        continue;

      PhSensorFrame out;
      out.kind = kind->first;
      out.index = kind->second;
      out.sequence = frame.get_frame_number();
      out.deviceTimeNs = static_cast<int64_t>(frame.get_timestamp() * 1e6);
      out.intrinsics = toIntrinsics(
          profile.as<rs2::video_stream_profile>().get_intrinsics());
      // Aligned depth sits on the colour grid, and so in the colour frame.
      out.toDevice = (kind->first == PhSensorStreamKind::Depth &&
                      frames.depthAlignedToColor)
                         ? toDeviceOf(PhSensorStreamKind::Color, 0)
                         : toDeviceOf(kind->first, kind->second);

      switch (kind->first) {
      case PhSensorStreamKind::Depth: {
        const int w = video.get_width();
        const int h = video.get_height();
        auto image = std::make_shared<PhImage>(w, h, PhPixelFormat::R32F);
        auto *dst = reinterpret_cast<float *>(image->data());
        const auto *src = static_cast<const uint8_t *>(video.get_data());
        const int stride = video.get_stride_in_bytes();
        for (int y = 0; y < h; ++y) {
          const auto *row = reinterpret_cast<const uint16_t *>(src + y * stride);
          for (int x = 0; x < w; ++x)
            dst[y * w + x] = static_cast<float>(row[x]) * _depthScale;
        }
        out.image = std::move(image);
        break;
      }
      case PhSensorStreamKind::Color:
        out.image = copyPlane<uint8_t>(video, PhPixelFormat::RGB8);
        break;
      case PhSensorStreamKind::Infrared:
        out.image = copyPlane<uint8_t>(video, PhPixelFormat::R8);
        break;
      default:
        continue;
      }
      frames.frames.push_back(std::move(out));
    }
  }

  PhMatrix4f toDeviceOf(PhSensorStreamKind kind, int index) const {
    auto it = _toDevice.find({kind, index});
    return it != _toDevice.end() ? it->second : PhMatrix4f::Identity();
  }

  rs2::context _context;
  std::string _serial;

  std::optional<rs2::pipeline> _pipeline;
  rs2::frame_queue _videoQueue{2, true};
  std::optional<rs2::align> _align;
  float _depthScale = 0.0f;
  bool _hasVideo = false;
  std::map<std::pair<PhSensorStreamKind, int>, PhMatrix4f> _toDevice;

  std::mutex _motionMutex;
  std::condition_variable _motionArrived;
  std::optional<MotionSample> _accel;
  std::optional<MotionSample> _gyro;
  uint64_t _motionSerial = 0; // bumped per sample, under _motionMutex
  uint64_t _motionSeen = 0;   // the serial last delivered
};

} // namespace

struct PhRealsenseProvider::Impl {
  // One context for the provider: librealsense keeps its device watcher and
  // backend state in it, and every handle shares it.
  rs2::context context;
};

PhRealsenseProvider::PhRealsenseProvider() : _impl(std::make_shared<Impl>()) {}

PhRealsenseProvider::~PhRealsenseProvider() = default;

std::string PhRealsenseProvider::name() const { return kName; }

std::vector<PhSensorDeviceInfo> PhRealsenseProvider::listDevices() const {
  std::vector<PhSensorDeviceInfo> devices;
  try {
    for (auto &&device : _impl->context.query_devices()) {
      PhSensorDeviceInfo info;
      info.serial = infoOf(device, RS2_CAMERA_INFO_SERIAL_NUMBER);
      if (info.serial.empty())
        continue;
      info.id = info.serial;
      info.name = infoOf(device, RS2_CAMERA_INFO_NAME);
      info.streams = streamsOf(device);
      devices.push_back(std::move(info));
    }
  } catch (const rs2::error &e) {
    PH_LOG_WARN("realsense: could not enumerate cameras: {}", e.what());
  }
  return devices;
}

std::unique_ptr<PhSensorDevice>
PhRealsenseProvider::openDevice(const std::string &id) {
  try {
    if (!findDevice(_impl->context, id))
      return nullptr;
  } catch (const rs2::error &e) {
    PH_LOG_WARN("realsense: could not open {}: {}", id, e.what());
    return nullptr;
  }
  return std::make_unique<PhRealsenseDevice>(_impl->context, id);
}
