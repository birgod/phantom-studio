#pragma once

#include "core/PhPointCloud.hpp"
#include "device/sensor/PhSensor.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// The interface between whoever measures and whoever uses a measurement.
//
// A plugin that drives hardware (or a simulator) creates one of these per
// sensing element of its device and publishes samples into it from whatever
// thread its driver runs on. Everything else -- graph nodes, textures, the 3D
// view, an ML pipeline -- reads the newest sample (latest), or every sample
// since the last look (since). Neither side knows the other: the engine never
// learns what the hardware is, and a consumer works the same against a real
// camera and a simulated one.
//
// Safe from any thread. A sample is immutable once published.
class PH_API PhSensor {
public:
  PhSensor(std::string kind, std::string name);
  virtual ~PhSensor();

  PhSensor(const PhSensor &) = delete;
  PhSensor &operator=(const PhSensor &) = delete;

  // Which kind it is: its sample type's kKind ("Camera", "LaserScan", or a
  // plugin's own).
  const std::string &kind() const { return _kind; }
  // The plugin's name for it, unique within its device ("Color", "Infrared
  // 1"). What a scene stores to say which sensor of a device it means.
  const std::string &name() const { return _name; }

  // Where the sensor sits on its device: its own frame in the device's. What
  // relates one sensor of a device to another (depth -> colour is
  // color.toDevice().inverse() * depth.toDevice()), and what places it under a
  // node in the 3D view.
  //
  // The device frame follows the optical convention (x right, y down, z
  // forward), whatever the device: a camera's optical frame drops straight in,
  // and a scanner (x forward, y left, z up) carries the turn into it in its
  // pose. That one convention is what lets the 3D view place any device under
  // a node the way it places a camera -- looking down the node's +z.
  PhMatrix4f toDevice() const;
  void setToDevice(const PhMatrix4f &pose);

  // Rises once per published sample: the cheapest "is there anything new".
  uint64_t frameCount() const;

  // ── Views of the newest sample (PhSensor.hpp) ──────────────────────────
  // For a consumer that does not know the kind: it asks, and shows what is
  // answered. Null / empty before the first sample, and always for a kind
  // without that view; hasPicture() / hasPoints() say which it is before any
  // sample arrives, so a consumer can set itself up.
  virtual bool hasPicture() const { return false; }
  virtual std::shared_ptr<const PhImage>
  latestPicture(const PhSensorViewParams &params = {}) const {
    (void)params;
    return nullptr;
  }
  virtual bool hasPoints() const { return false; }
  virtual std::shared_ptr<PhPointCloud>
  latestPoints(const PhSensorViewParams &params = {}) const {
    (void)params;
    return nullptr;
  }
  virtual std::optional<PhCameraIntrinsics> latestIntrinsics() const {
    return std::nullopt;
  }
  virtual std::optional<float> latestBeam() const { return std::nullopt; }
  virtual bool hasMesh() const { return false; }
  virtual std::shared_ptr<const PhMesh3d> latestMesh() const { return nullptr; }
  // When the newest sample was taken, on PhFrameStamp::now()'s clock; 0 before
  // the first.
  virtual int64_t latestTimeNs() const { return 0; }
  // Every kept sample published after `frameCount` as fields, oldest first
  // (phSensorFields), and `frameCount` moved to the last of them: for a log
  // that keeps every sample, not the newest.
  virtual bool hasFields() const { return false; }
  virtual std::vector<PhSensorRow> fieldsSince(uint64_t &frameCount) const {
    (void)frameCount;
    return {};
  }

protected:
  // For PhSensorOf: stamps the host time when the producer left it out and
  // counts the sample. Returns the new count. Called with `_mutex` held.
  uint64_t admit(PhSensorStamp &stamp);

  mutable std::mutex _mutex;

private:
  std::string _kind;
  std::string _name;
  PhMatrix4f _toDevice = PhMatrix4f::Identity();
  uint64_t _frameCount = 0;
};

// A sensor of one kind, carrying that kind's sample (PhSensor.hpp).
//
// Keeps the newest sample, and as many before it as `history` asks: an IMU at
// 400 Hz read by a graph at 60 Hz would otherwise lose six samples in seven, so
// its producer keeps a few hundred and a consumer that integrates them reads
// since(); a camera keeps only its newest frame.
//
// Answers the views its sample type has overloads for (phSensorPicture and the
// rest), found where it is instantiated -- so a plugin's kind declares its
// overloads before it uses PhSensorOf with it.
template <typename Frame> class PhSensorOf : public PhSensor {
public:
  using FramePtr = std::shared_ptr<const Frame>;
  static constexpr const char *kKind = Frame::kKind;

  explicit PhSensorOf(std::string name, size_t history = 1)
      : PhSensor(kKind, std::move(name)), _history(history ? history : 1) {}

  // Producer side.
  void publish(Frame frame) {
    std::lock_guard<std::mutex> lock(_mutex);
    const uint64_t count = admit(frame.stamp);
    _recent.emplace_back(count,
                         std::make_shared<const Frame>(std::move(frame)));
    while (_recent.size() > _history)
      _recent.pop_front();
  }

  // Consumer side. Null before the first sample.
  FramePtr latest() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _recent.empty() ? nullptr : _recent.back().second;
  }

  // Every kept sample published after `frameCount` (a value frameCount()
  // returned earlier), oldest first. Samples that fell out of the history
  // before they were asked for are gone; compare the count to notice.
  std::vector<FramePtr> since(uint64_t frameCount) const {
    std::lock_guard<std::mutex> lock(_mutex);
    std::vector<FramePtr> frames;
    for (const auto &[count, frame] : _recent)
      if (count > frameCount)
        frames.push_back(frame);
    return frames;
  }

  // ── Views ──────────────────────────────────────────────────────────────
  static constexpr bool kHasPicture = requires(
      const Frame &f, const PhSensorViewParams &p) { phSensorPicture(f, p); };
  static constexpr bool kHasPoints = requires(
      const Frame &f, const PhSensorViewParams &p) { phSensorPoints(f, p); };
  static constexpr bool kHasIntrinsics =
      requires(const Frame &f) { phSensorIntrinsics(f); };
  static constexpr bool kHasMesh =
      requires(const Frame &f) { phSensorMesh(f); };
  static constexpr bool kHasBeam =
      requires(const Frame &f) { phSensorBeam(f); };
  static constexpr bool kHasFields =
      requires(const Frame &f) { phSensorFields(f); };

  bool hasFields() const override { return kHasFields; }
  std::vector<PhSensorRow> fieldsSince(uint64_t &frameCount) const override {
    std::vector<PhSensorRow> rows;
    if constexpr (kHasFields) {
      std::vector<FramePtr> frames;
      {
        std::lock_guard<std::mutex> lock(_mutex);
        for (const auto &[count, frame] : _recent)
          if (count > frameCount) {
            frames.push_back(frame);
            frameCount = count;
          }
      }
      for (const FramePtr &frame : frames)
        rows.push_back({frame->stamp.hostTimeNs, phSensorFields(*frame)});
    }
    return rows;
  }

  bool hasPicture() const override { return kHasPicture; }
  std::shared_ptr<const PhImage>
  latestPicture(const PhSensorViewParams &params = {}) const override {
    if constexpr (kHasPicture) {
      if (FramePtr frame = latest())
        return phSensorPicture(*frame, params);
    }
    (void)params;
    return nullptr;
  }

  bool hasPoints() const override { return kHasPoints; }
  std::shared_ptr<PhPointCloud>
  latestPoints(const PhSensorViewParams &params = {}) const override {
    if constexpr (kHasPoints) {
      if (FramePtr frame = latest())
        return phSensorPoints(*frame, params);
    }
    (void)params;
    return nullptr;
  }

  std::optional<PhCameraIntrinsics> latestIntrinsics() const override {
    if constexpr (kHasIntrinsics) {
      if (FramePtr frame = latest())
        return phSensorIntrinsics(*frame);
    }
    return std::nullopt;
  }

  bool hasMesh() const override { return kHasMesh; }
  std::shared_ptr<const PhMesh3d> latestMesh() const override {
    if constexpr (kHasMesh) {
      if (FramePtr frame = latest())
        return phSensorMesh(*frame);
    }
    return nullptr;
  }

  std::optional<float> latestBeam() const override {
    if constexpr (kHasBeam) {
      if (FramePtr frame = latest())
        return phSensorBeam(*frame);
    }
    return std::nullopt;
  }

  int64_t latestTimeNs() const override {
    FramePtr frame = latest();
    return frame ? frame->stamp.hostTimeNs : 0;
  }

private:
  size_t _history;
  std::deque<std::pair<uint64_t, FramePtr>> _recent;
};

using PhCameraSensor = PhSensorOf<PhCameraFrame>;
using PhImuSensor = PhSensorOf<PhImuFrame>;
using PhTagSensor = PhSensorOf<PhTagFrame>;
using PhSkeletonSensor = PhSensorOf<PhSkeletonFrame>;
using PhExpressionSensor = PhSensorOf<PhExpressionFrame>;
using PhPoseSensor = PhSensorOf<PhPoseFrame>;
using PhMeshSensor = PhSensorOf<PhMeshFrame>;
using PhLensEncoderSensor = PhSensorOf<PhLensEncoderFrame>;
using PhTimecodeSensor = PhSensorOf<PhTimecodeFrame>;

// The sensor as it read at `timeNs` (PhFrameStamp::now()'s clock, against each
// sample's host time), between the two kept samples around it: a pose turns the
// short way, so a pan through +-180 degrees does not swing back through zero.
// Before the oldest kept sample, that sample; after the newest, the newest --
// nothing is guessed ahead. Empty before the first sample.
PH_API std::optional<PhPoseFrame> phPoseAt(const PhPoseSensor &sensor,
                                           int64_t timeNs);
PH_API std::optional<PhLensEncoderFrame>
phLensEncoderAt(const PhLensEncoderSensor &sensor, int64_t timeNs);

// Where a timecode is at `timeNs`: frames since 00:00:00:00, fractional,
// counted on from the newest sample at its speed (nothing is counted past a
// stopped one). The sample comes back with it, its timecode the frame showing
// then. Empty before the first sample.
struct PhTimecodePosition {
  double frames = 0.0;
  PhTimecodeFrame frame;
};
PH_API std::optional<PhTimecodePosition>
phTimecodeAt(const PhTimecodeSensor &sensor, int64_t timeNs);

// Downcast by kind. The kind is checked rather than the C++ type, so a sensor
// made in a plugin's module converts the same as one made here.
template <typename S>
std::shared_ptr<S> phSensorCast(const std::shared_ptr<PhSensor> &sensor) {
  if (!sensor || sensor->kind() != S::kKind)
    return nullptr;
  return std::static_pointer_cast<S>(sensor);
}