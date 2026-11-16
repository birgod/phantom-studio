#include "device/sensor/PhSensors.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

PhSensor::PhSensor(std::string kind, std::string name)
    : _kind(std::move(kind)), _name(std::move(name)) {}

PhSensor::~PhSensor() = default;

PhMatrix4f PhSensor::toDevice() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _toDevice;
}

void PhSensor::setToDevice(const PhMatrix4f &pose) {
  std::lock_guard<std::mutex> lock(_mutex);
  _toDevice = pose;
}

uint64_t PhSensor::frameCount() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _frameCount;
}

uint64_t PhSensor::admit(PhSensorStamp &stamp) {
  if (stamp.hostTimeNs == 0)
    stamp.hostTimeNs = PhFrameStamp::now();
  return ++_frameCount;
}

// ── Views (PhSensor.hpp) ─────────────────────────────────────────────────
// Points in each sensor's own frame (the Optical axes), which is what the 3D
// view places with the sensor's pose.

std::shared_ptr<const PhImage> phSensorPicture(const PhCameraFrame &frame,
                                               const PhSensorViewParams &) {
  if (!frame.image)
    return nullptr;
  if (frame.image->format() == PhPixelFormat::RGBA8)
    return frame.image;
  return PhImageOps::convert(*frame.image, PhPixelFormat::RGBA8);
}

std::shared_ptr<PhPointCloud> phSensorPoints(const PhSkeletonFrame &frame,
                                             const PhSensorViewParams &) {
  auto cloud = std::make_shared<PhPointCloud>();
  std::vector<PhPointCloud::Point> points;
  points.reserve(frame.positions.size());
  for (size_t j = 0; j < frame.positions.size(); ++j) {
    if (j < frame.confidence.size() && frame.confidence[j] <= 0.0f)
      continue;
    PhPointCloud::Point point;
    point.position = frame.positions[j];
    point.intensity = j < frame.confidence.size() ? frame.confidence[j] : 1.0f;
    points.push_back(point);
  }
  cloud->setPoints(std::move(points));
  return cloud;
}

namespace {

template <typename Frame, typename Mix>
std::optional<Frame> frameAt(const PhSensorOf<Frame> &sensor, int64_t timeNs,
                             Mix mix) {
  const auto frames = sensor.since(0);
  if (frames.empty())
    return std::nullopt;
  const auto after = std::upper_bound(
      frames.begin(), frames.end(), timeNs,
      [](int64_t time, const auto &f) { return time < f->stamp.hostTimeNs; });
  if (after == frames.begin())
    return *frames.front();
  if (after == frames.end())
    return *frames.back();
  const Frame &a = **(after - 1);
  const Frame &b = **after;
  const float t = static_cast<float>(
      static_cast<double>(timeNs - a.stamp.hostTimeNs) /
      static_cast<double>(b.stamp.hostTimeNs - a.stamp.hostTimeNs));
  Frame mixed = mix(a, b, t);
  mixed.stamp = a.stamp;
  mixed.stamp.hostTimeNs = timeNs;
  return mixed;
}

} // namespace

std::optional<PhPoseFrame> phPoseAt(const PhPoseSensor &sensor,
                                    int64_t timeNs) {
  return frameAt(
      sensor, timeNs, [](const PhPoseFrame &a, const PhPoseFrame &b, float t) {
        PhPoseFrame frame;
        frame.position = PhVector3f(a.position.toEigen() * (1 - t) +
                                    b.position.toEigen() * t);
        frame.rotation =
            PhQuaternionf(a.rotation.toEigen().slerp(t, b.rotation.toEigen()));
        return frame;
      });
}

std::optional<PhLensEncoderFrame>
phLensEncoderAt(const PhLensEncoderSensor &sensor, int64_t timeNs) {
  return frameAt(
      sensor, timeNs,
      [](const PhLensEncoderFrame &a, const PhLensEncoderFrame &b, float t) {
        PhLensEncoderFrame frame;
        frame.zoom = a.zoom + (b.zoom - a.zoom) * t;
        frame.focus = a.focus + (b.focus - a.focus) * t;
        frame.iris = a.iris + (b.iris - a.iris) * t;
        frame.hasIris = a.hasIris && b.hasIris;
        return frame;
      });
}

std::optional<PhTimecodePosition> phTimecodeAt(const PhTimecodeSensor &sensor,
                                               int64_t timeNs) {
  const auto kept = sensor.since(0);
  if (kept.empty())
    return std::nullopt;
  // The newest sample taken by then; before all of them, the oldest.
  auto from = kept.front();
  for (const auto &frame : kept)
    if (frame->stamp.hostTimeNs <= timeNs)
      from = frame;
  PhTimecodePosition position;
  position.frame = *from;
  position.frames = static_cast<double>(from->timecode.toFrameNumber());
  if (from->running) {
    const double fps = from->timecode.ratio().toFps();
    position.frames += static_cast<double>(timeNs - from->stamp.hostTimeNs) *
                       1e-9 * fps * from->speed;
    // A hair over, so a moment computed from a frame's start lands on it.
    position.frame.timecode = from->timecode.plusFrames(
        static_cast<int64_t>(std::floor(position.frames + 1e-6)) -
        from->timecode.toFrameNumber());
  }
  return position;
}

// Shared sensor enums, reflected once for every sensor node's and component's
// editor.
PH_REGISTRATION {
  PhEnum<PhSensorAxes>("SensorAxes")
      .module("Sensor")
      .value("Optical", PhSensorAxes::Optical)
      .value("Scene", PhSensorAxes::Scene);
}
