#include "scene/graph/nodes/device/PhSensorNodes.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhPointCloud.hpp"
#include "core/PhTensor.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cmath>
#include <numbers>

namespace {

// PhVariant cannot hold a const shared_ptr (it erases the type through void),
// so the const stops here -- see PhTextureSourceNode. Samples are immutable by
// convention past this point, as images on pins already are.
template <typename T> PhVariant pin(const std::shared_ptr<const T> &value) {
  return value ? PhVariant(std::const_pointer_cast<T>(value)) : PhVariant();
}

constexpr float kDegreesPerRadian = 180.0f / std::numbers::pi_v<float>;

double seconds(const PhSensorStamp &stamp) {
  return static_cast<double>(stamp.hostTimeNs) * 1e-9;
}

} // namespace

// ── Camera ─────────────────────────────────────────────────────────────────

struct PhCameraSensorNode::Impl {
  PhCameraSensor::FramePtr frame;
};

PhCameraSensorNode::PhCameraSensorNode()
    : PhSensorNode(PhCameraSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Camera Sensor");
  addOutput("image", "image");
  addOutput("timestamp", "number");
  addExecOutput("received");
  addOutput("frame", "cameraFrame");
}

PhCameraSensorNode::~PhCameraSensorNode() = default;

void PhCameraSensorNode::process() {
  auto sensor = current<PhCameraSensor>();
  const bool received = takeNew(sensor);
  if (received)
    _impl->frame = sensor->latest();

  auto outs = getOutputs();
  const auto &frame = _impl->frame;
  outs[0]->setValue(frame ? pin(frame->image) : PhVariant());
  outs[1]->setValue(frame ? seconds(frame->stamp) : 0.0);
  findOutput("frame")->setValue(pin(frame));
  // Fired here rather than from the producer: the pins belong to the graph
  // thread, and this is the step the values above became visible on.
  if (received)
    trigger("received");
}

// ── Depth ──────────────────────────────────────────────────────────────────

struct PhDepthSensorNode::Impl {
  PhDepthSensor::FramePtr frame;
};

PhDepthSensorNode::PhDepthSensorNode()
    : PhSensorNode(PhDepthSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Depth Sensor");
  addOutput("frame", "depthFrame");
  addOutput("depth", "image");
  addOutput("color", "image");
  addOutput("timestamp", "number");
  addExecOutput("received");
}

PhDepthSensorNode::~PhDepthSensorNode() = default;

void PhDepthSensorNode::process() {
  auto sensor = current<PhDepthSensor>();
  const bool received = takeNew(sensor);
  if (received)
    _impl->frame = sensor->latest();

  auto outs = getOutputs();
  const auto &frame = _impl->frame;
  outs[0]->setValue(pin(frame));
  outs[1]->setValue(frame ? pin(frame->depth) : PhVariant());
  outs[2]->setValue(frame ? pin(frame->color) : PhVariant());
  outs[3]->setValue(frame ? seconds(frame->stamp) : 0.0);
  if (received)
    trigger("received");
}

// ── IMU ────────────────────────────────────────────────────────────────────

struct PhImuSensorNode::Impl {
  PhVector3f accel = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f gyro = PhVector3f(0.0f, 0.0f, 0.0f);
  double timestamp = 0.0;
};

PhImuSensorNode::PhImuSensorNode()
    : PhSensorNode(PhImuSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("IMU Sensor");
  addOutput("accel", "vec3");
  addOutput("gyro", "vec3");
  addOutput("samples", "number");
  addOutput("timestamp", "number");
  addExecOutput("received");
}

PhImuSensorNode::~PhImuSensorNode() = default;

void PhImuSensorNode::process() {
  auto sensor = current<PhImuSensor>();
  const bool received = takeNew(sensor);
  size_t samples = 0;
  if (received) {
    // Every sample since the last step, so neither half is lost when the
    // device sends accelerometer and gyroscope as separate samples.
    for (const auto &frame : sensor->since(lastTaken())) {
      if (frame->hasAccel)
        _impl->accel = frame->accel;
      if (frame->hasGyro)
        _impl->gyro = frame->gyro;
      _impl->timestamp = seconds(frame->stamp);
      ++samples;
    }
  }

  auto outs = getOutputs();
  outs[0]->setValue(PhVariant(std::make_shared<PhVector3f>(_impl->accel)));
  outs[1]->setValue(PhVariant(std::make_shared<PhVector3f>(_impl->gyro)));
  outs[2]->setValue(static_cast<double>(samples));
  outs[3]->setValue(_impl->timestamp);
  if (received)
    trigger("received");
}

// ── Pose ───────────────────────────────────────────────────────────────────

struct PhPoseSensorNode::Impl {
  PhPoseSensor::FramePtr frame;
};

PhPoseSensorNode::PhPoseSensorNode()
    : PhSensorNode(PhPoseSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Pose Sensor");
  addOutput("position", "vec3");
  addOutput("rotation", "vec3");
  addOutput("timestamp", "number");
  addExecOutput("received");
}

PhPoseSensorNode::~PhPoseSensorNode() = default;

void PhPoseSensorNode::process() {
  auto sensor = current<PhPoseSensor>();
  const bool received = takeNew(sensor);
  if (received)
    _impl->frame = sensor->latest();
  const auto &frame = _impl->frame;
  const PhPoseFrame pose = frame ? *frame : PhPoseFrame{};
  auto outs = getOutputs();
  outs[0]->setValue(PhVariant(std::make_shared<PhVector3f>(pose.position)));
  outs[1]->setValue(PhVariant(std::make_shared<PhVector3f>(
      PhVector3f(pose.rotation.toEulerYXZ().toEigen() * kDegreesPerRadian))));
  outs[2]->setValue(frame ? seconds(frame->stamp) : 0.0);
  if (received)
    trigger("received");
}

// ── Lens encoder ───────────────────────────────────────────────────────────

struct PhLensEncoderSensorNode::Impl {
  PhLensEncoderSensor::FramePtr frame;
};

PhLensEncoderSensorNode::PhLensEncoderSensorNode()
    : PhSensorNode(PhLensEncoderSensor::kKind),
      _impl(std::make_unique<Impl>()) {
  setName("Lens Encoder Sensor");
  addOutput("zoom", "number");
  addOutput("focus", "number");
  addOutput("iris", "number");
  addOutput("timestamp", "number");
  addExecOutput("received");
}

PhLensEncoderSensorNode::~PhLensEncoderSensorNode() = default;

void PhLensEncoderSensorNode::process() {
  auto sensor = current<PhLensEncoderSensor>();
  const bool received = takeNew(sensor);
  if (received)
    _impl->frame = sensor->latest();
  const auto &frame = _impl->frame;
  auto outs = getOutputs();
  outs[0]->setValue(frame ? static_cast<double>(frame->zoom) : 0.0);
  outs[1]->setValue(frame ? static_cast<double>(frame->focus) : 0.0);
  outs[2]->setValue(frame ? static_cast<double>(frame->iris) : 0.0);
  outs[3]->setValue(frame ? seconds(frame->stamp) : 0.0);
  if (received)
    trigger("received");
}

// ── Timecode ───────────────────────────────────────────────────────────────

struct PhTimecodeSensorNode::Impl {
  int64_t label = INT64_MIN;
  bool running = false;
};

PhTimecodeSensorNode::PhTimecodeSensorNode()
    : PhSensorNode(PhTimecodeSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Timecode Sensor");
  addOutput("timecode", "string");
  addOutput("hours", "number");
  addOutput("minutes", "number");
  addOutput("seconds", "number");
  addOutput("frames", "number");
  addOutput("time", "number");
  addOutput("frameNumber", "number");
  addOutput("speed", "number");
  addOutput("running", "bool");
  addExecOutput("frame");
  addExecOutput("started");
  addExecOutput("stopped");
}

PhTimecodeSensorNode::~PhTimecodeSensorNode() = default;

void PhTimecodeSensorNode::process() {
  auto sensor = current<PhTimecodeSensor>();
  const auto at =
      sensor ? phTimecodeAt(*sensor, PhFrameStamp::now()) : std::nullopt;
  auto set = [this](const char *name, PhVariant value) {
    if (auto *port = findOutput(name))
      port->setValue(std::move(value));
  };
  if (!at) {
    set("timecode", PhVariant(std::string()));
    set("running", PhVariant(false));
    return;
  }
  const PhTimecode &tc = at->frame.timecode;
  set("timecode", PhVariant(tc.toString()));
  set("hours", PhVariant(static_cast<double>(tc.hours())));
  set("minutes", PhVariant(static_cast<double>(tc.minutes())));
  set("seconds", PhVariant(static_cast<double>(tc.seconds())));
  set("frames", PhVariant(static_cast<double>(tc.frames())));
  const PhFrameRatio r = tc.ratio();
  set("time",
      PhVariant(r.numerator > 0 ? at->frames * r.denominator / r.numerator
                                : 0.0));
  set("frameNumber", PhVariant(std::floor(at->frames + 1e-6)));
  set("speed", PhVariant(at->frame.speed));
  set("running", PhVariant(at->frame.running));
  const int64_t label = tc.toFrameNumber();
  if (label != _impl->label) {
    _impl->label = label;
    trigger("frame");
  }
  if (at->frame.running != _impl->running) {
    _impl->running = at->frame.running;
    trigger(_impl->running ? "started" : "stopped");
  }
}

// ── Range ──────────────────────────────────────────────────────────────────

struct PhRangeSensorNode::Impl {
  PhRangeSensor::FramePtr frame;
};

PhRangeSensorNode::PhRangeSensorNode()
    : PhSensorNode(PhRangeSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Range Sensor");
  addOutput("range", "number");
  addOutput("valid", "bool");
  addOutput("timestamp", "number");
  addExecOutput("received");
}

PhRangeSensorNode::~PhRangeSensorNode() = default;

void PhRangeSensorNode::process() {
  auto sensor = current<PhRangeSensor>();
  const bool received = takeNew(sensor);
  if (received)
    _impl->frame = sensor->latest();

  const auto &frame = _impl->frame;
  bool valid = false;
  if (frame)
    valid = frame->range > 0.0f && frame->range >= frame->minRange &&
            (frame->maxRange <= 0.0f || frame->range <= frame->maxRange);
  auto outs = getOutputs();
  outs[0]->setValue(frame ? static_cast<double>(frame->range) : 0.0);
  outs[1]->setValue(PhVariant(valid));
  outs[2]->setValue(frame ? seconds(frame->stamp) : 0.0);
  if (received)
    trigger("received");
}

// ── Laser scan ─────────────────────────────────────────────────────────────

struct PhLaserScanSensorNode::Impl {
  PhLaserScanSensor::FramePtr frame;
  std::shared_ptr<PhTensor> ranges;
  std::shared_ptr<PhPointCloud> cloud;
};

PhLaserScanSensorNode::PhLaserScanSensorNode()
    : PhSensorNode(PhLaserScanSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Laser Scan Sensor");
  addOutput("frame", "laserScanFrame");
  addOutput("ranges", "tensor");
  addOutput("pointCloud", "pointCloud");
  addOutput("timestamp", "number");
  addExecOutput("received");
}

PhLaserScanSensorNode::~PhLaserScanSensorNode() = default;

void PhLaserScanSensorNode::process() {
  auto sensor = current<PhLaserScanSensor>();
  const bool received = takeNew(sensor);
  if (received) {
    _impl->frame = sensor->latest();
    const auto &frame = *_impl->frame;
    _impl->ranges =
        frame.ranges.empty()
            ? nullptr
            : PhTensor::fromFloats({static_cast<int64_t>(frame.ranges.size())},
                                   frame.ranges.data());
    _impl->cloud =
        std::make_shared<PhPointCloud>(PhRangeOps::scanToPointCloud(frame));
  }

  auto outs = getOutputs();
  const auto &frame = _impl->frame;
  outs[0]->setValue(pin(frame));
  outs[1]->setValue(_impl->ranges ? PhVariant(_impl->ranges) : PhVariant());
  outs[2]->setValue(_impl->cloud ? PhVariant(_impl->cloud) : PhVariant());
  outs[3]->setValue(frame ? seconds(frame->stamp) : 0.0);
  if (received)
    trigger("received");
}

// ── Point cloud ────────────────────────────────────────────────────────────

struct PhPointCloudSensorNode::Impl {
  PhPointCloudSensor::FramePtr frame;
  std::shared_ptr<PhPointCloud> cloud;
};

PhPointCloudSensorNode::PhPointCloudSensorNode()
    : PhSensorNode(PhPointCloudSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("Point Cloud Sensor");
  addOutput("frame", "pointCloudFrame");
  addOutput("pointCloud", "pointCloud");
  addOutput("timestamp", "number");
  addExecOutput("received");
}

PhPointCloudSensorNode::~PhPointCloudSensorNode() = default;

void PhPointCloudSensorNode::process() {
  auto sensor = current<PhPointCloudSensor>();
  const bool received = takeNew(sensor);
  if (received) {
    _impl->frame = sensor->latest();
    _impl->cloud = std::make_shared<PhPointCloud>(
        PhRangeOps::cloudToPointCloud(*_impl->frame));
  }

  auto outs = getOutputs();
  const auto &frame = _impl->frame;
  outs[0]->setValue(pin(frame));
  outs[1]->setValue(_impl->cloud ? PhVariant(_impl->cloud) : PhVariant());
  outs[2]->setValue(frame ? seconds(frame->stamp) : 0.0);
  if (received)
    trigger("received");
}
PH_REGISTRATION {
  PhType<PhCameraSensorNode>("CameraSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhDepthSensorNode>("DepthSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhImuSensorNode>("ImuSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhPoseSensorNode>("PoseSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhLensEncoderSensorNode>("LensEncoderSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhTimecodeSensorNode>("TimecodeSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhRangeSensorNode>("RangeSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhLaserScanSensorNode>("LaserScanSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhPointCloudSensorNode>("PointCloudSensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
}
