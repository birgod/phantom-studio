#include "PhMockSensorProvider.hpp"
#include "PhImage.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <mutex>
#include <numbers>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr float kSphereRadius = 0.3f;
constexpr float kSphereDistance = 1.2f;
constexpr float kSphereSwing = 0.5f;
constexpr int kSwingFrames = 90; // one swing per three seconds at 30 fps
constexpr float kGravity = 9.80665f;

// Room the LiDAR stands in, in its own frame (x forward, y left).
constexpr float kRoomFront = 3.0f;
constexpr float kRoomBack = 2.0f;
constexpr float kRoomSide = 1.5f;
constexpr int kScanRays = 360;

enum class Shape { DepthCamera, Rangefinder, Lidar };

struct DeviceSpec {
  Shape shape;
  const char *name;
  std::vector<PhSensorStreamInfo> streams;
};

const std::map<std::string, DeviceSpec> &specs() {
  static const std::map<std::string, DeviceSpec> table = {
      {PhMockSensorProvider::kDepthCamera,
       {Shape::DepthCamera,
        "Mock Depth Camera",
        {{PhSensorStreamKind::Color, 0, "Color"},
         {PhSensorStreamKind::Depth, 0, "Depth"},
         {PhSensorStreamKind::Infrared, 0, "Infrared"},
         {PhSensorStreamKind::Accel, 0, "Accel"},
         {PhSensorStreamKind::Gyro, 0, "Gyro"}}}},
      {PhMockSensorProvider::kRangefinder,
       {Shape::Rangefinder,
        "Mock Rangefinder",
        {{PhSensorStreamKind::Range, 0, "Range"}}}},
      {PhMockSensorProvider::kLidar,
       {Shape::Lidar,
        "Mock 2D LiDAR",
        {{PhSensorStreamKind::Scan, 0, "Scan"}}}},
  };
  return table;
}

} // namespace

struct PhMockSensorProvider::State {
  struct Device {
    bool startFails = false;
    int startCount = 0;
    PhSensorConfig lastConfig;
  };
  mutable std::mutex mutex;
  std::map<std::string, Device> devices;
};

namespace {

constexpr int kDefaultWidth = PhMockSensorProvider::kDefaultWidth;
constexpr int kDefaultHeight = PhMockSensorProvider::kDefaultHeight;
constexpr int kDefaultFps = PhMockSensorProvider::kDefaultFps;
constexpr float kDepthWall = PhMockSensorProvider::kDepthWall;
constexpr float kFovY = PhMockSensorProvider::kFovY;

class MockDevice : public PhSensorDevice {
public:
  MockDevice(std::string id, const DeviceSpec &spec,
             std::shared_ptr<PhMockSensorProvider::State> state)
      : _id(std::move(id)), _spec(spec), _state(std::move(state)) {}

  bool start(const PhSensorConfig &config) override {
    {
      std::lock_guard<std::mutex> lock(_state->mutex);
      auto &device = _state->devices[_id];
      if (device.startFails)
        return false;
      ++device.startCount;
      device.lastConfig = config;
    }

    _config = {};
    for (const auto &request : config.streams) {
      const bool offered =
          std::ranges::any_of(_spec.streams, [&](const auto &stream) {
            return stream.kind == request.kind && stream.index == request.index;
          });
      if (offered)
        _config.streams.push_back(request);
    }
    if (_config.streams.empty())
      return false;
    _config.alignDepthToColor = config.alignDepthToColor;

    int fps = 0;
    for (const auto &stream : _config.streams)
      fps = std::max(fps, stream.fps);
    if (fps <= 0)
      fps = _spec.shape == Shape::Lidar         ? 10
            : _spec.shape == Shape::Rangefinder ? 50
                                                : kDefaultFps;
    _period = std::chrono::nanoseconds(1'000'000'000 / fps);
    _next = Clock::now();
    _frame = 0;
    return true;
  }

  void stop() override { _config = {}; }

  bool waitFrames(std::chrono::milliseconds timeout,
                  PhSensorFrameSet &frames) override {
    if (_config.streams.empty())
      return false;
    const auto deadline = Clock::now() + timeout;
    if (_next > deadline) {
      std::this_thread::sleep_until(deadline);
      return false;
    }
    std::this_thread::sleep_until(_next);
    // Fallen behind by more than a frame (a debugger stop, a slow consumer):
    // pick up from now rather than delivering a burst of stale frames.
    const auto now = Clock::now();
    _next = now - _next > _period ? now + _period : _next + _period;

    const int64_t deviceTimeNs =
        static_cast<int64_t>(_frame) * _period.count();
    switch (_spec.shape) {
    case Shape::DepthCamera:
      fillCamera(frames, deviceTimeNs);
      break;
    case Shape::Rangefinder:
      fillRange(frames, deviceTimeNs);
      break;
    case Shape::Lidar:
      fillScan(frames, deviceTimeNs);
      break;
    }
    ++_frame;
    return true;
  }

  std::vector<PhSensorOption> options() override {
    if (_spec.shape != Shape::DepthCamera)
      return {};
    PhSensorOption emitter;
    emitter.name = "Emitter Enabled";
    emitter.description = "Project the dot pattern into the infrared image";
    emitter.value = _emitter ? 1.0f : 0.0f;
    emitter.max = 1.0f;
    emitter.step = 1.0f;
    emitter.defaultValue = 1.0f;
    return {emitter};
  }

  bool setOption(const std::string &name, float value) override {
    if (_spec.shape != Shape::DepthCamera || name != "Emitter Enabled")
      return false;
    _emitter = value >= 0.5f;
    return true;
  }

private:
  PhSensorFrame frameOf(PhSensorStreamKind kind, int64_t deviceTimeNs) const {
    PhSensorFrame frame;
    frame.kind = kind;
    frame.sequence = _frame;
    frame.deviceTimeNs = deviceTimeNs;
    return frame;
  }

  void fillCamera(PhSensorFrameSet &frames, int64_t deviceTimeNs) const {
    const PhSensorStreamRequest *color =
        _config.find(PhSensorStreamKind::Color);
    const PhSensorStreamRequest *depth =
        _config.find(PhSensorStreamKind::Depth);
    const PhSensorStreamRequest *infrared =
        _config.find(PhSensorStreamKind::Infrared);

    auto sizeOf = [](const PhSensorStreamRequest *request) {
      const int w =
          request && request->width > 0 ? request->width : kDefaultWidth;
      const int h =
          request && request->height > 0 ? request->height : kDefaultHeight;
      return std::pair{w, h};
    };

    const float phase = 2.0f * std::numbers::pi_v<float> *
                        static_cast<float>(_frame % kSwingFrames) /
                        static_cast<float>(kSwingFrames);
    const PhVector3f sphere(kSphereSwing * std::sin(phase), 0.0f,
                            kSphereDistance);

    // One camera sees everything, so aligning depth to colour is rendering
    // depth on the colour grid.
    const bool aligned = depth && color && _config.alignDepthToColor;
    if (depth) {
      const auto [w, h] = sizeOf(aligned ? color : depth);
      PhSensorFrame frame = frameOf(PhSensorStreamKind::Depth, deviceTimeNs);
      frame.intrinsics = PhSensorIntrinsics::fromFovY(w, h, kFovY);
      frame.minRange = 0.1f;
      frame.maxRange = 10.0f;
      auto image = std::make_shared<PhImage>(w, h, PhPixelFormat::R32F);
      auto *out = reinterpret_cast<float *>(image->data());
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
          out[y * w + x] = trace(frame.intrinsics, sphere, x, y).depth;
      frame.image = std::move(image);
      frames.frames.push_back(std::move(frame));
      frames.depthAlignedToColor = aligned;
    }
    if (color) {
      const auto [w, h] = sizeOf(color);
      PhSensorFrame frame = frameOf(PhSensorStreamKind::Color, deviceTimeNs);
      frame.intrinsics = PhSensorIntrinsics::fromFovY(w, h, kFovY);
      auto image = std::make_shared<PhImage>(w, h, PhPixelFormat::RGB8);
      uint8_t *out = image->data();
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
          const Hit hit = trace(frame.intrinsics, sphere, x, y);
          uint8_t *px = out + (static_cast<size_t>(y) * w + x) * 3;
          if (hit.sphere) {
            px[0] = static_cast<uint8_t>(60 + 195 * hit.shade);
            px[1] = static_cast<uint8_t>(30 * hit.shade);
            px[2] = static_cast<uint8_t>(30 * hit.shade);
          } else {
            const uint8_t tone = hit.checker ? 200 : 120;
            px[0] = tone;
            px[1] = tone;
            px[2] = static_cast<uint8_t>(tone + 30);
          }
        }
      frame.image = std::move(image);
      frames.frames.push_back(std::move(frame));
    }
    if (infrared) {
      const auto [w, h] = sizeOf(infrared);
      PhSensorFrame frame =
          frameOf(PhSensorStreamKind::Infrared, deviceTimeNs);
      frame.intrinsics = PhSensorIntrinsics::fromFovY(w, h, kFovY);
      auto image = std::make_shared<PhImage>(w, h, PhPixelFormat::R8);
      uint8_t *out = image->data();
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
          const Hit hit = trace(frame.intrinsics, sphere, x, y);
          int value = static_cast<int>(40 + 120 / (hit.depth * hit.depth));
          // A sparse dot grid stands in for the projector's pattern.
          if (_emitter && (x % 7 == 3) && (y % 7 == 3))
            value += 80;
          out[y * w + x] = static_cast<uint8_t>(std::min(value, 255));
        }
      frame.image = std::move(image);
      frames.frames.push_back(std::move(frame));
    }
    // At rest and level: the accelerometer feels the floor pushing up, which
    // in the optical frame (y down) is -y.
    if (_config.has(PhSensorStreamKind::Accel)) {
      PhSensorFrame frame = frameOf(PhSensorStreamKind::Accel, deviceTimeNs);
      frame.values = {0.0f, -kGravity, 0.0f};
      frames.frames.push_back(std::move(frame));
    }
    if (_config.has(PhSensorStreamKind::Gyro)) {
      PhSensorFrame frame = frameOf(PhSensorStreamKind::Gyro, deviceTimeNs);
      frame.values = {0.0f, 0.0f, 0.0f};
      frames.frames.push_back(std::move(frame));
    }
  }

  void fillRange(PhSensorFrameSet &frames, int64_t deviceTimeNs) const {
    PhSensorFrame frame = frameOf(PhSensorStreamKind::Range, deviceTimeNs);
    const float phase = 2.0f * std::numbers::pi_v<float> *
                        static_cast<float>(_frame % 200) / 200.0f;
    frame.values = {1.0f + 0.5f * std::sin(phase)};
    frame.minRange = 0.05f;
    frame.maxRange = 4.0f;
    frames.frames.push_back(std::move(frame));
  }

  void fillScan(PhSensorFrameSet &frames, int64_t deviceTimeNs) const {
    PhSensorFrame frame = frameOf(PhSensorStreamKind::Scan, deviceTimeNs);
    frame.scan.angleMin = -std::numbers::pi_v<float>;
    frame.scan.angleIncrement =
        2.0f * std::numbers::pi_v<float> / static_cast<float>(kScanRays);
    frame.minRange = 0.1f;
    frame.maxRange = 12.0f;
    frame.values.resize(kScanRays);
    for (int i = 0; i < kScanRays; ++i) {
      const float angle =
          frame.scan.angleMin + frame.scan.angleIncrement * static_cast<float>(i);
      const float dx = std::cos(angle);
      const float dy = std::sin(angle);
      float range = frame.maxRange;
      if (dx > 1e-6f)
        range = std::min(range, kRoomFront / dx);
      if (dx < -1e-6f)
        range = std::min(range, -kRoomBack / dx);
      if (std::abs(dy) > 1e-6f)
        range = std::min(range, kRoomSide / std::abs(dy));
      frame.values[i] = range;
    }
    frames.frames.push_back(std::move(frame));
  }

  struct Hit {
    float depth = 0.0f;
    bool sphere = false;
    bool checker = false;
    float shade = 0.0f;
  };

  // The ray through pixel (x, y), against the sphere and then the wall.
  static Hit trace(const PhSensorIntrinsics &k, const PhVector3f &sphere,
                   int x, int y) {
    const PhVector3f ray =
        k.deproject(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f,
                    1.0f)
            .normalized();
    Hit hit;
    const float b = ray.dot(sphere);
    const float c = sphere.squaredNorm() - kSphereRadius * kSphereRadius;
    const float discriminant = b * b - c;
    if (discriminant >= 0.0f) {
      const float t = b - std::sqrt(discriminant);
      const PhVector3f point = ray * t;
      const PhVector3f normal = (point - sphere) / kSphereRadius;
      hit.depth = point.z();
      hit.sphere = true;
      // Lit from over the camera's shoulder: up (-y) and toward the camera.
      hit.shade = std::clamp(
          normal.dot(PhVector3f(-0.3f, -0.5f, -0.8f).normalized()), 0.0f, 1.0f);
      return hit;
    }
    const float t = kDepthWall / ray.z();
    const PhVector3f point = ray * t;
    hit.depth = kDepthWall;
    hit.checker = (static_cast<int>(std::floor(point.x() / 0.25f)) +
                   static_cast<int>(std::floor(point.y() / 0.25f))) %
                      2 ==
                  0;
    return hit;
  }

  std::string _id;
  const DeviceSpec &_spec;
  std::shared_ptr<PhMockSensorProvider::State> _state;

  PhSensorConfig _config;
  std::chrono::nanoseconds _period{0};
  Clock::time_point _next;
  uint64_t _frame = 0;
  bool _emitter = true;
};

} // namespace

std::string PhMockSensorProvider::qualifiedId(const std::string &localId) {
  return std::string(kName) + ":" + localId;
}

PhMockSensorProvider::PhMockSensorProvider()
    : _state(std::make_shared<State>()) {}

PhMockSensorProvider::~PhMockSensorProvider() = default;

std::string PhMockSensorProvider::name() const { return kName; }

std::vector<PhSensorDeviceInfo> PhMockSensorProvider::listDevices() const {
  std::vector<PhSensorDeviceInfo> devices;
  for (const auto &[id, spec] : specs()) {
    PhSensorDeviceInfo info;
    info.id = id;
    info.name = spec.name;
    info.streams = spec.streams;
    devices.push_back(std::move(info));
  }
  return devices;
}

std::unique_ptr<PhSensorDevice>
PhMockSensorProvider::openDevice(const std::string &id) {
  auto it = specs().find(id);
  if (it == specs().end())
    return nullptr;
  return std::make_unique<MockDevice>(id, it->second, _state);
}

void PhMockSensorProvider::setStartFails(const std::string &localId,
                                         bool fails) {
  std::lock_guard<std::mutex> lock(_state->mutex);
  _state->devices[localId].startFails = fails;
}

int PhMockSensorProvider::startCount(const std::string &localId) const {
  std::lock_guard<std::mutex> lock(_state->mutex);
  auto it = _state->devices.find(localId);
  return it != _state->devices.end() ? it->second.startCount : 0;
}

PhSensorConfig
PhMockSensorProvider::lastConfig(const std::string &localId) const {
  std::lock_guard<std::mutex> lock(_state->mutex);
  auto it = _state->devices.find(localId);
  return it != _state->devices.end() ? it->second.lastConfig : PhSensorConfig{};
}
