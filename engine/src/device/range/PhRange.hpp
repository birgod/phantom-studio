#pragma once

#include "core/PhPointCloud.hpp"
#include "device/sensor/PhSensors.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Distances measured by a beam: one (a laser rangefinder, an ultrasonic), a fan
// of them (a 2D LiDAR), or a whole cloud of returns (a 3D LiDAR). No lens and
// no pixel grid, which is what sets them apart from a depth camera
// (PhDepthCamera.hpp).

// Scanner (x forward, y left, z up) -> optical (x right, y down, z forward):
// the pose a scanner mounted at its device's origin takes (PhSensor::toDevice).
inline PhMatrix4f phSensorScannerToOptical() {
  PhMatrix4f m = PhMatrix4f::Zero();
  m(0, 1) = -1.0f; // right = -left
  m(1, 2) = -1.0f; // down = -up
  m(2, 0) = 1.0f;  // forward
  m(3, 3) = 1.0f;
  return m;
}

struct PhRangeFrame {
  static constexpr const char *kKind = "Range";
  PhSensorStamp stamp;
  float range =
      0.0f; // metres along the beam (+z of the sensor's optical frame)
  float minRange = 0.0f;
  float maxRange = 0.0f;
};

// A planar scan: ray i is at angleMin + i * angleIncrement, counter-clockwise
// about +z of the scanner's frame from +x (x forward, y left -- the ROS
// LaserScan convention most 2D LiDAR drivers already speak).
struct PhLaserScanFrame {
  static constexpr const char *kKind = "LaserScan";
  PhSensorStamp stamp;
  std::vector<float> ranges;      // 0 = no return
  std::vector<float> intensities; // empty when the device reports none
  float angleMin = 0.0f;
  float angleIncrement = 0.0f;
  float minRange = 0.0f;
  float maxRange = 0.0f;
};

// A 3D scanner's returns (or any cloud a device measures), in the sensor's own
// frame -- for a scanner x forward, y left, z up; its pose on the device
// carries the turn into the device frame.
struct PhPointCloudFrame {
  static constexpr const char *kKind = "PointCloud";
  PhSensorStamp stamp;
  std::shared_ptr<const PhPointCloud> points;
  // The working range; a return outside it is noise. 0 = unknown.
  float minRange = 0.0f;
  float maxRange = 0.0f;
};

using PhRangeSensor = PhSensorOf<PhRangeFrame>;
using PhLaserScanSensor = PhSensorOf<PhLaserScanFrame>;
using PhPointCloudSensor = PhSensorOf<PhPointCloudFrame>;

PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhRangeFrame &frame, const PhSensorViewParams &params);
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhLaserScanFrame &frame, const PhSensorViewParams &params);
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhPointCloudFrame &frame,
               const PhSensorViewParams &params);
inline float phSensorBeam(const PhRangeFrame &frame) { return frame.range; }
inline PhSensorFields phSensorFields(const PhRangeFrame &frame) {
  return {{"range", double(frame.range)}};
}

namespace PhRangeOps {

// A planar scan -> points. They lie in the scanner's plane (z = 0 of its frame:
// x forward, y left), which in scene axes is the floor (x, z). Intensity
// carries the device's intensity, or the range when it reports none.
PH_API PhPointCloud scanToPointCloud(const PhLaserScanFrame &frame,
                                     PhSensorAxes axes = PhSensorAxes::Scene);

// A 3D scanner's cloud -> points in the chosen axes: its own frame (x forward,
// y left, z up) passed through, or turned into scene axes. Colour and
// intensity kept; a point without intensity takes its distance. Returns
// outside the sample's working range are dropped.
PH_API PhPointCloud cloudToPointCloud(const PhPointCloudFrame &frame,
                                      PhSensorAxes axes = PhSensorAxes::Scene);

} // namespace PhRangeOps

// ── The scanner ────────────────────────────────────────────────────────────
// What every LiDAR has, whichever SDK drives it. A plugin implements PhLidar
// and derives a PhLidarResource; the thread, retrying and the common settings
// are written once there.

// Where the packets come from. Stored in assets by name, so new inputs are
// appended, never inserted.
enum class PhLidarInput : uint8_t {
  Network, // the scanner itself, over UDP
  Capture, // a packet capture recorded from one, replayed
};

// What every scanner is started with. A change restarts it.
struct PhLidarConfig {
  PhLidarInput input = PhLidarInput::Network;
  std::string capturePath;
  bool captureRepeat = true;
  float captureRate = 1.0f; // 1 is as recorded

  bool operator==(const PhLidarConfig &) const = default;
};

// The sensors a scanner publishes into. Null for an IMU it was not asked for.
struct PhLidarSensors {
  std::shared_ptr<PhPointCloudSensor> points;
  std::shared_ptr<PhImuSensor> imu;
};

// A running scanner. Made and destroyed on the resource's driver thread.
class PH_API PhLidar {
public:
  virtual ~PhLidar() = default;

  // Where the packets come from, for the log and the status.
  virtual const std::string &source() const = 0;

  // Move packets along for up to `timeout`. An SDK with threads of its own has
  // nothing to do here and leaves the default, which waits. False when the
  // source has failed and wants starting again. May throw.
  virtual bool pump(std::chrono::milliseconds timeout);

  // When the last cloud or IMU sample arrived; the epoch before any did.
  // Silence is not a failure: a scanner away on the network comes back on its
  // own.
  virtual std::chrono::steady_clock::time_point lastData() const = 0;

  // What the scanner says it is. Empty until it has said.
  virtual std::string serialNumber() const { return {}; }

  // A capture played to its end, not to be played again.
  virtual bool finished() const { return false; }
};
